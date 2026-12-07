#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

struct t { const char *label; const char *path; int read_ok; int write_ok; };
static const struct t tests[] = {
    {"abl-a",     "/dev/block/by-name/abl_a",   1, 0},
    {"abl-b",     "/dev/block/by-name/abl_b",   1, 0},
    {"modem-a",   "/dev/block/by-name/modem_a", 1, 0},
    {"modem-b",   "/dev/block/by-name/modem_b", 1, 0},
    {"boot-a",    "/dev/block/by-name/boot_a",  1, 1},
    {"loop0",     "/dev/loop0",                 1, 1},
    {"null",      "/dev/null",                  1, 1},
};

int main(void) {
    int i, fail = 0;
    printf("BG === write-only protection test begin ===\n");
    for (i = 0; i < (int)(sizeof(tests) / sizeof(tests[0])); i++) {
        int fd = open(tests[i].path, O_RDONLY);
        int rok = (fd >= 0);
        printf("BG %-10s %-24s READ-%s", tests[i].label, tests[i].path, rok ? "OK" : "FAIL");
        if (fd >= 0) close(fd);

        fd = open(tests[i].path, O_WRONLY);
        int wok = (fd >= 0);
        int werr = errno;
        printf("  WRITE-%s", wok ? "OK" : "FAIL");
        if (wok) close(fd);
        else printf(" errno=%d (%s)", werr, strerror(werr));
        printf("\n");

        if (rok != tests[i].read_ok) { printf("BG BAD read expectation: %s\n", tests[i].label); fail++; }
        if (wok != tests[i].write_ok) { printf("BG BAD write expectation: %s\n", tests[i].label); fail++; }
    }
    printf("BG === write-only end fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
