/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the PS5 does not have. The SDK offers functions that the console's libraries lack: the program links,
 * and the first call jumps to a random address. */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
int sceKernelVirtualQuery(const void *address, int flags, void *info, size_t size);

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
    char info[256];
    return !sceKernelVirtualQuery(address, 0, info, 72);
}

/* Logs the functions that Java needs and the console lacks. Returns how many there are. */
int kodi_java_check_console(void (*log)(const char *))
{
    return check_imports(imports, sizeof(imports) / sizeof(imports[0]), is_mapped, log);
}
#endif
