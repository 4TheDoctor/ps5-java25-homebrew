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

/* The console's realpath() refuses every path inside the sandbox, and outside it crashes on a symbolic link
 * (/dev/urandom is one), because it calls a function that the console does not have. This one tidies the
 * path and checks that it is there. It does not follow links; the app's folder and the discs have none. */
char *__wrap_realpath(const char *path, char *out)
{
    char tidy[1024];
    size_t used = 0;
    struct stat info;
    if (!path) { errno = EINVAL; return NULL; }
    if (!*path) { errno = ENOENT; return NULL; }
    if (*path != '/') used = strlen(strcpy(tidy, "/app0")); /* where getcwd() says Java is */
    while (*path) {
        const size_t length = strcspn(path, "/");
        if (length == 2 && !strncmp(path, "..", 2)) {
            while (used && tidy[--used] != '/') {}
        } else if (length && !(length == 1 && *path == '.')) {
            if (used + length + 2 > sizeof(tidy)) { errno = ENAMETOOLONG; return NULL; }
            tidy[used++] = '/';
            memcpy(tidy + used, path, length);
            used += length;
        }
        path += length;
        path += *path == '/';
    }
    if (!used) tidy[used++] = '/';
    tidy[used] = 0;
    if (__wrap_stat(tidy, &info)) return NULL;
    return out ? strcpy(out, tidy) : strdup(tidy);
}
