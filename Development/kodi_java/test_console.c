/* cc -o /tmp/test_console test_console.c && /tmp/test_console */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#define HOST_TEST 1
#define getcwd console_getcwd
#include "console.c"
#undef getcwd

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
    puts("console ok");
    return 0;
}
