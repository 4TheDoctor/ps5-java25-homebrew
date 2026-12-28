/* cc -o /tmp/test_threads test_threads.c && /tmp/test_threads */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define HOST_TEST 1
static int notes;
static void kodi_java_note(const char *text, int error) { (void)text; (void)error; ++notes; }

/* A console that has no memory left for thread stacks of its own. */
static int refuse, blocks;
static void *run(void *thread);
static int real_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *x)
{
    if (refuse && f != run) return EAGAIN;
    return pthread_create(t, a, f, x);
}
static int real_join(pthread_t t, void **v) { return pthread_join(t, v); }
static void *big_memory(size_t size)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) return NULL;
    ++blocks;
    return p;
}
#include "threads.c"

static int ran;
static void *work(void *x)
{
    char deep[256 * 1024];
    memset(deep, 1, sizeof(deep));
    __atomic_fetch_add(&ran, deep[100], __ATOMIC_RELAXED);
    return (char *)x + 1;
}
static void *leaves(void *x) { __atomic_fetch_add(&ran, 1, __ATOMIC_RELAXED); pthread_exit(x); }

int main(void)
{
    pthread_t t;
    pthread_attr_t a;
    void *value;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    /* Nothing changes while the console gives threads. */
    assert(!java_thread_create(&t, &a, work, (void *)4) && !java_thread_join(t, &value) && value == (void *)5);
    assert(!blocks && !notes);
    refuse = 1;
    assert(!java_thread_create(&t, &a, work, (void *)8) && !java_thread_join(t, &value) && value == (void *)9);
    assert(blocks == 1 && notes);
    /* Java's threads are detached: their stacks are used again once they are over. */
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    for (int i = 0; i < 300; ++i) {
        assert(!java_thread_create(&t, &a, i % 2 ? work : leaves, NULL));
        usleep(500);
    }
    for (int i = 0; i < 200 && ran < 302; ++i) usleep(5000);
    assert(ran == 302 && blocks < 20);
    /* Too many at once is an error, not a crash. */
    big_memory_left = 0;
    pthread_attr_setstacksize(&a, 1024 * 1024);
    assert(java_thread_create(&t, &a, work, NULL) == EAGAIN);
    puts("threads ok");
    return 0;
}
