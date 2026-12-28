/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the PS5 does not have. The SDK offers functions that the console's libraries lack: the program links,
 * and the first call jumps to a random address. */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static void (*tell)(const char *);

/* The same trouble can come back for every file: the first few times are enough. */
void kodi_java_note(const char *text, int error)
{
    static int said;
    char line[160];
    if (!tell || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) >= 12) return;
    snprintf(line, sizeof(line), "%s (error %d)", text, error);
    tell(line);
}

/* Java maps the index of a jar into memory. When the console refuses, read it instead. */
void *__real_mmap(void *address, size_t size, int protection, int flags, int fd, off_t offset);
void *__wrap_mmap(void *address, size_t size, int protection, int flags, int fd, off_t offset)
{
    void *memory = __real_mmap(address, size, protection, flags, fd, offset);
    if (memory == MAP_FAILED && fd < 0) {
        const int none = errno;
        char line[96];
        snprintf(line, sizeof(line), "no memory for a block of %zu KB", size / 1024);
        kodi_java_note(line, none);
        errno = none;
    }
    if (memory != MAP_FAILED || fd < 0 || (flags & (MAP_ANON | MAP_FIXED)) || protection != PROT_READ) return memory;
    const int error = errno;
    memory = __real_mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    size_t done = 0;
    while (memory != MAP_FAILED && done < size) {
        const ssize_t n = pread(fd, (char *)memory + done, size - done, offset + (off_t)done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { munmap(memory, size); memory = MAP_FAILED; }
        if (n <= 0) break; /* past the end of the file a mapping has zeros too */
        done += (size_t)n;
    }
    kodi_java_note("mmap refused a file, reading it instead", error);
    if (memory == MAP_FAILED) errno = error;
    return memory;
}

/* Java compares this with its user.dir, which this port sets to /app0. */
char *getcwd(char *buf, size_t size)
{
    static const char folder[] = "/app0";
    if (!buf) {
        if (!size) size = sizeof(folder);
        if (size >= sizeof(folder)) buf = malloc(size);
    } else if (!size) {
        errno = EINVAL;
        return NULL;
    }
    if (size < sizeof(folder)) { errno = ERANGE; return NULL; }
    if (!buf) { errno = ENOMEM; return NULL; }
    return memcpy(buf, folder, sizeof(folder));
}

typedef struct { const char *name; const void *address; } imported;

static int check_imports(const imported *list, size_t count, int (*mapped)(const void *), void (*log)(const char *))
{
    int missing = 0;
    char line[160];
    for (size_t i = 0; i < count; ++i) {
        if (list[i].address && mapped(list[i].address)) continue;
        snprintf(line, sizeof(line), "this console does not have %s (%p)", list[i].name, list[i].address);
        log(line);
        ++missing;
    }
    return missing;
}

#ifndef HOST_TEST
int sceKernelQueryMemoryProtection(void *address, void **start, void **end, uint32_t *protection);

#define IMPORT(name) extern char import_##name[] __asm__(#name);
#include "imports.inc"
#undef IMPORT
#define IMPORT(name) {#name, import_##name},
static const imported imports[] = {
#include "imports.inc"
};
#undef IMPORT

static int is_mapped(const void *address)
{
    void *start, *end;
    uint32_t protection;
    return !sceKernelQueryMemoryProtection((void *)address, &start, &end, &protection);
}

int sceKernelConfiguredFlexibleMemorySize(size_t *size);
int sceKernelAvailableFlexibleMemorySize(size_t *size);
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *found, size_t *size);

/* Thread stacks and most of Java's own blocks come from the small memory; heaps from the large one. */
void kodi_java_memory(const char *when, void (*log)(const char *))
{
    size_t all = 0, small = 0, large = 0;
    int64_t at = 0;
    char line[160];
    sceKernelConfiguredFlexibleMemorySize(&all);
    sceKernelAvailableFlexibleMemorySize(&small);
    sceKernelAvailableDirectMemorySize(0, sceKernelGetDirectMemorySize(), 0x4000, &at, &large);
    snprintf(line, sizeof(line), "memory free %s: small %zu of %zu MB, large %zu MB in one piece", when,
             small >> 20, all >> 20, large >> 20);
    log(line);
}

/* Logs the functions that Java needs and the console lacks. Returns how many there are. */
int kodi_java_check_console(void (*log)(const char *))
{
    tell = log;
    return check_imports(imports, sizeof(imports) / sizeof(imports[0]), is_mapped, log);
}
#endif
