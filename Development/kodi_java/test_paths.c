/* cc -Wl,... is not needed here: the real calls are replaced by ones that remember the path. */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#define HOST_TEST 1
static void kodi_java_note(const char *text, int error) { (void)text; (void)error; }
#include "paths.c"
static char seen[1024];
int __real_open(const char *p, int f, ...) { (void)f; strcpy(seen, p); return 3; }
int __real__open(const char *p, int f, ...) { (void)f; strcpy(seen, p); return 3; }
static int gone;
int __real_stat(const char *p, struct stat *s) { (void)s; strcpy(seen, p); if (gone) { errno = ENOENT; return -1; } return 0; }
int __real_lstat(const char *p, struct stat *s) { (void)s; strcpy(seen, p); return 0; }
int __real_access(const char *p, int m) { (void)m; strcpy(seen, p); return 0; }
int __real_statvfs(const char *p, struct statvfs *s) { (void)s; strcpy(seen, p); return 0; }
FILE *__real_fopen(const char *p, const char *m) { (void)m; strcpy(seen, p); return NULL; }
DIR *__real_opendir(const char *p) { strcpy(seen, p); return NULL; }
static int refuse;
char *__real_realpath(const char *p, char *o) { strcpy(seen, p); if (refuse) { errno = refuse; return NULL; } if (!o) o = malloc(1024); return strcpy(o, p); }
int main(void)
{
    char out[1024];
    struct stat s;
    /* Before Kodi says where the app is, nothing changes. */
    __wrap_stat("/app0/a", &s); assert(!strcmp(seen, "/app0/a"));
    kodi_java_set_app_folder("/mnt/sandbox/pfsmnt/PPSA99420-app0");
    __wrap_open("/app0/assets/java17/lib/modules", O_RDONLY);
    assert(!strcmp(seen, "/mnt/sandbox/pfsmnt/PPSA99420-app0/assets/java17/lib/modules"));
    __wrap_opendir("/app0"); assert(!strcmp(seen, "/mnt/sandbox/pfsmnt/PPSA99420-app0"));
    __wrap_stat("/app0x/a", &s); assert(!strcmp(seen, "/app0x/a"));
    __wrap_fopen("/data/homebrew/x", "r"); assert(!strcmp(seen, "/data/homebrew/x"));
    assert(!strcmp(__wrap_realpath("/app0/assets/java17", out), "/app0/assets/java17"));
    assert(!strcmp(seen, "/mnt/sandbox/pfsmnt/PPSA99420-app0/assets/java17"));
    assert(!strcmp(__wrap_realpath("/data/x", out), "/data/x"));
    assert(kodi_java_path(NULL, out, sizeof(out)) == NULL);
    /* The console may refuse to follow a path that is there. */
    refuse = EPERM;
    assert(!strcmp(__wrap_realpath("/app0/extra/a.jar", out), "/app0/extra/a.jar"));
    assert(!__wrap_realpath("/app0/../a.jar", out) && errno == EPERM);
    /* It refuses one that is not there with the same error. Java must hear that it is not there, */
    /* or it takes a question about a missing file for a failure. */
    gone = 1;
    assert(!__wrap_realpath("/app0/none.class", out) && errno == ENOENT);
    gone = 0;
    refuse = ENOENT;
    assert(!__wrap_realpath("/app0/none", out) && errno == ENOENT);
    refuse = 0;
    /* Options written with the real folder reach Java with the name it knows. */
    kodi_java_option("--patch-module=java.base=/mnt/sandbox/pfsmnt/PPSA99420-app0/a.jar:"
                     "/mnt/sandbox/pfsmnt/PPSA99420-app0/b.jar", out, sizeof(out));
    assert(!strcmp(out, "--patch-module=java.base=/app0/a.jar:/app0/b.jar"));
    kodi_java_option("-Xrs", out, sizeof(out)); assert(!strcmp(out, "-Xrs"));
    kodi_java_option("-Dx=/mnt/sandbox/pfsmnt/PPSA99420-app0x/a", out, sizeof(out));
    assert(!strcmp(out, "-Dx=/mnt/sandbox/pfsmnt/PPSA99420-app0x/a"));
    assert(!kodi_java_option("0123456789", out, 5));
    puts("paths ok");
    return 0;
}
