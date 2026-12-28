/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A PS5 app has little of the memory that thread stacks come from, and Kodi and Java share it. When the
 * console refuses a thread, give it a stack from the large memory. A thread cannot free the stack it stands
 * on, so its stack is used again, or freed, once the thread has been joined. */
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

#define STACK_PAGE ((size_t)0x4000)
#define MOST_THREADS 96

#ifndef HOST_TEST
void kodi_java_note(const char *text, int error);
int scePthreadCreate(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *, const char *);
int scePthreadJoin(pthread_t, void **);
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *);
int sceKernelMapDirectMemory(void **, size_t, int, int, int64_t, size_t);
int sceKernelReleaseDirectMemory(int64_t, size_t);
int sceKernelAvailableFlexibleMemorySize(size_t *);

/* The console's own names answer with 0x80020000 + errno. */
static int plain(int code) { return code & 0xffff; }
static int real_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *x)
{
    return plain(scePthreadCreate(t, a, f, x, "Java"));
}
static int real_join(pthread_t t, void **v) { return plain(scePthreadJoin(t, v)); }
static void *big_memory(size_t size)
{
    int64_t start = -1;
    void *base = NULL;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, STACK_PAGE, 12, &start)) return NULL;
    if (sceKernelMapDirectMemory(&base, size, 0x03, 0, start, STACK_PAGE)) {
        sceKernelReleaseDirectMemory(start, size);
        return NULL;
    }
    return base;
}
#define java_thread_create pthread_create
#define java_thread_join pthread_join
#endif

enum { IDLE, RUNNING, OVER };
typedef struct {
    char *stack;
    size_t size;
    pthread_t id;
    void *(*entry)(void *);
    void *argument;
    int state;
    int detached;
} own_thread;

static own_thread threads[MOST_THREADS];
static pthread_mutex_t threads_lock = PTHREAD_MUTEX_INITIALIZER;
static size_t big_memory_left = 128 * 1024 * 1024;

static void over(void *thread) { __atomic_store_n(&((own_thread *)thread)->state, OVER, __ATOMIC_RELEASE); }

static void *run(void *thread)
{
    own_thread *own = thread;
    void *value;
    pthread_cleanup_push(over, own); /* also when the thread ends with pthread_exit */
    value = own->entry(own->argument);
    pthread_cleanup_pop(1);
    return value;
}

/* A thread with room for `size`, or NULL. Call with the lock held. */
static own_thread *take(size_t size)
{
    own_thread *empty = NULL;
    for (own_thread *t = threads; t < threads + MOST_THREADS; ++t) {
        if (t->detached && __atomic_load_n(&t->state, __ATOMIC_ACQUIRE) == OVER && !real_join(t->id, NULL)) {
            t->detached = 0;
            t->state = IDLE;
        }
        if (t->state != IDLE) continue;
        /* Java protects the end of its stacks. */
        if (t->stack && t->size == size && !mprotect(t->stack, size, PROT_READ | PROT_WRITE)) return t;
        if (!t->stack && !empty) empty = t;
    }
    if (!empty || size > big_memory_left || !(empty->stack = big_memory(size))) return NULL;
    big_memory_left -= size;
    empty->size = size;
    return empty;
}

int java_thread_create(pthread_t *thread, const pthread_attr_t *given, void *(*entry)(void *), void *argument)
{
    const int refused = real_create(thread, given, entry, argument);
    if (refused != EAGAIN && refused != ENOMEM) return refused;
    static int said;
    if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
        kodi_java_note("no stack for a thread, using the large memory", refused);
    size_t size = 1024 * 1024;
    int detach = PTHREAD_CREATE_JOINABLE;
    if (given) {
        pthread_attr_getstacksize(given, &size);
        pthread_attr_getdetachstate(given, &detach);
    }
    size = (size + STACK_PAGE - 1) & ~(STACK_PAGE - 1);
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes)) return refused;
    pthread_mutex_lock(&threads_lock);
    int result = refused;
    own_thread *own = take(size);
    if (own && !(result = pthread_attr_setstack(&attributes, own->stack, size))) {
        own->entry = entry;
        own->argument = argument;
        own->detached = 0;
        own->state = RUNNING;
        result = real_create(&own->id, &attributes, run, own);
        if (result) {
            own->state = IDLE;
            kodi_java_note("no thread, even with a stack", result);
        } else {
            own->detached = detach == PTHREAD_CREATE_DETACHED;
            *thread = own->id;
        }
    }
    pthread_mutex_unlock(&threads_lock);
    pthread_attr_destroy(&attributes);
    return result;
}

int java_thread_join(pthread_t thread, void **value)
{
    const int result = real_join(thread, value);
    if (result) return result;
    pthread_mutex_lock(&threads_lock);
    for (own_thread *t = threads; t < threads + MOST_THREADS; ++t)
        if (t->state != IDLE && !t->detached && pthread_equal(t->id, thread)) { t->state = IDLE; break; }
    pthread_mutex_unlock(&threads_lock);
    return 0;
}
