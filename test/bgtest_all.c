#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

struct t { const char *label; const char *path; int read_ok; int write_ok; };
static const struct t tests[] = {
    {"abl-a",   "/dev/block/by-name/abl_a",   0, 0},
    {"abl-b",   "/dev/block/by-name/abl_b",   0, 0},
    {"modem-a", "/dev/block/by-name/modem_a", 0, 0},
    {"modem-b", "/dev/block/by-name/modem_b", 0, 0},
    {"boot-a",  "/dev/block/by-name/boot_a",  0, 0},
    {"boot-b",  "/dev/block/by-name/boot_b",  0, 0},
    {"ram0",    "/dev/ram0",                  0, 0},
    {"loop0",   "/dev/loop0",                 1, 1},
    {"loop1",   "/dev/loop1",                 1, 1},
    {"null",    "/dev/null",                  1, 1},
    {"console", "/dev/console",               1, 1},
    {"regular", "/etc/hostname",              1, 1},
};

static void check(const char *label, const char *path, int writable, int expect_ok, int *fail)
{
    int fd = open(path, writable ? O_WRONLY : O_RDONLY);
    int ok = (fd >= 0);
    int err = errno;
    printf("BG %-10s %-24s %s-%s", label, path, writable ? "WRITE" : "READ", ok ? "OK" : "FAIL");
    if (!ok)
        printf(" errno=%d (%s)", err, strerror(err));
    printf("\n");
    if (fd >= 0)
        close(fd);
    if (ok != expect_ok) {
        printf("BG BAD expectation: %s %s got=%d expect=%d\n", label, writable ? "WRITE" : "READ", ok, expect_ok);
        (*fail)++;
    }
    if (!ok && err != EPERM) {
        printf("BG BAD errno: %s expected EPERM(1) got=%d\n", label, err);
        (*fail)++;
    }
}

int main(void)
{
    int i, fail = 0;
    printf("BG === v1.8 all-block test begin ===\n");
    for (i = 0; i < (int)(sizeof(tests) / sizeof(tests[0])); i++) {
        check(tests[i].label, tests[i].path, 0, tests[i].read_ok, &fail);
        check(tests[i].label, tests[i].path, 1, tests[i].write_ok, &fail);
    }
    printf("BG === v1.8 all-block end fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
