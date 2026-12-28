/* cc -o /tmp/test_console test_console.c && /tmp/test_console */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define HOST_TEST 1
#define getcwd console_getcwd
#include "console.c"
#undef getcwd

static int refuse_files;
void *__real_mmap(void *a, size_t n, int prot, int flags, int fd, off_t at)
{
    if (fd >= 0 && refuse_files) { errno = ENODEV; return MAP_FAILED; }
    return mmap(a, n, prot, flags, fd, at);
}

static int mapped(const void *address) { return address != (void *)0x1395cc06; }
static char said[256];
static void log_line(const char *text) { strncat(said, text, sizeof(said) - strlen(said) - 1); }

int main(void)
{
    char out[16];
    assert(console_getcwd(out, sizeof(out)) == out && !strcmp(out, "/app0"));
    char *own = console_getcwd(NULL, 0);
    assert(own && !strcmp(own, "/app0"));
    free(own);
    errno = 0; assert(!console_getcwd(out, 5) && errno == ERANGE);
    errno = 0; assert(!console_getcwd(out, 0) && errno == EINVAL);

    const imported some[] = {{"open", (void *)main}, {"gone", (void *)0x1395cc06}, {"none", NULL}};
    assert(check_imports(some, 3, mapped, log_line) == 2);
    assert(strstr(said, "gone") && strstr(said, "none") && !strstr(said, "open"));
    /* A file that cannot be mapped is read instead, but never when the program wants to write to it. */
    char name[] = "/tmp/test-console-XXXXXX";
    const int fd = mkstemp(name);
    assert(fd >= 0 && write(fd, "0123456789", 10) == 10);
    for (refuse_files = 0; refuse_files < 2; ++refuse_files) {
        const char *seen = __wrap_mmap(NULL, 10, PROT_READ, MAP_SHARED, fd, 0);
        assert(seen != MAP_FAILED && !memcmp(seen, "0123456789", 10));
        assert(!munmap((void *)seen, 10));
    }
    refuse_files = 1;
    errno = 0;
    assert(__wrap_mmap(NULL, 10, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED && errno == ENODEV);
    close(fd);
    unlink(name);
    puts("console ok");
    return 0;
}
