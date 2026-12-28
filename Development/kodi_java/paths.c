/* SPDX-License-Identifier: GPL-3.0-or-later */
/* This Java looks for its files in /app0. Kodi leaves the sandbox at start-up, and from then on the app's
 * folder has another name. Every call that takes a path comes through here (linked with --wrap), and a path
 * in /app0 is changed to the real one. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifndef HOST_TEST
void kodi_java_note(const char *text, int error);
#endif

static char app_folder[512] = "/app0";

void kodi_java_set_app_folder(const char *folder)
{
    if (folder && strlen(folder) < sizeof(app_folder)) strcpy(app_folder, folder);
}

const char *kodi_java_path(const char *path, char *out, size_t size)
{
    if (!path || strncmp(path, "/app0", 5) || (path[5] && path[5] != '/')) return path;
    if (strlen(app_folder) + strlen(path + 5) + 1 > size) return path;
    strcpy(out, app_folder);
    return strcat(out, path + 5);
}

/* The other way round, for the options Kodi gives Java. Returns 0 when the text does not fit. */
int kodi_java_option(const char *text, char *out, size_t size)
{
    const size_t folder = strlen(app_folder);
    size_t used = 0;
    while (*text) {
        const int here = !strncmp(text, app_folder, folder) && (text[folder] == '/' || !text[folder]);
        const char *piece = here ? "/app0" : text;
        const size_t length = here ? 5 : 1;
        if (used + length + 1 > size) return 0;
        memcpy(out + used, piece, length);
        used += length;
        text += here ? folder : 1;
    }
    out[used] = 0;
    return 1;
}

#define REAL char real[1024]; path = kodi_java_path(path, real, sizeof(real))

int __real_open(const char *, int, ...);
int __real__open(const char *, int, ...);
int __real_stat(const char *, struct stat *);
int __real_lstat(const char *, struct stat *);
int __real_access(const char *, int);
int __real_statvfs(const char *, struct statvfs *);
FILE *__real_fopen(const char *, const char *);
DIR *__real_opendir(const char *);
char *__real_realpath(const char *, char *);

static int mode_of(int flags, va_list list) { return flags & O_CREAT ? va_arg(list, int) : 0; }

int __wrap_open(const char *path, int flags, ...)
{
    va_list list;
    va_start(list, flags);
    const int mode = mode_of(flags, list);
    va_end(list);
    REAL;
    return __real_open(path, flags, mode);
}
int __wrap__open(const char *path, int flags, ...)
{
    va_list list;
    va_start(list, flags);
    const int mode = mode_of(flags, list);
    va_end(list);
    REAL;
    return __real__open(path, flags, mode);
}
int __wrap_stat(const char *path, struct stat *out) { REAL; return __real_stat(path, out); }
int __wrap_lstat(const char *path, struct stat *out) { REAL; return __real_lstat(path, out); }
int __wrap_access(const char *path, int mode) { REAL; return __real_access(path, mode); }
int __wrap_statvfs(const char *path, struct statvfs *out) { REAL; return __real_statvfs(path, out); }
FILE *__wrap_fopen(const char *path, const char *mode) { REAL; return __real_fopen(path, mode); }
DIR *__wrap_opendir(const char *path) { REAL; return __real_opendir(path); }
/* The console may refuse to follow a path that is there. Without it, Java opens no jar. */
static char *as_it_is(const char *asked, const char *path, char *out)
{
    const int error = errno;
    struct stat info;
    if (*asked != '/' || strlen(asked) >= 1024 || strstr(asked, "/.") || strstr(asked, "//")) {
        errno = error;
        return NULL;
    }
    if (__real_stat(path, &info)) {
        if (errno != ENOENT && errno != ENOTDIR) errno = error;
        return NULL;
    }
    static int said;
    if (!said++) kodi_java_note("realpath refused, using paths as they are", error);
    return out ? strcpy(out, asked) : strdup(asked);
}

/* The answer goes back with the name Java knows, because it compares it with its own folders. */
char *__wrap_realpath(const char *path, char *out)
{
    const char *asked = path;
    REAL;
    char *result = __real_realpath(path, out);
    if (!result && errno != ENOENT) return as_it_is(asked, path, out);
    if (result && path != asked && strlen(result) >= strlen(app_folder) &&
        !strncmp(result, app_folder, strlen(app_folder))) {
        const size_t folder = strlen(app_folder);
        if (folder >= 5) {
            memmove(result + 5, result + folder, strlen(result + folder) + 1);
            memcpy(result, "/app0", 5);
        }
    }
    return result;
}
