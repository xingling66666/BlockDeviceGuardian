#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

struct t { const char *label; const char *path; int expect_ok; };
static const struct t tests[] = {
    {"allow-userdata", "/dev/block/by-name/userdata", 1},
    {"allow-metadata", "/dev/block/by-name/metadata", 1},
    {"allow-misc", "/dev/block/by-name/misc", 1},
    {"deny-abl-a", "/dev/block/by-name/abl_a", 0},
    {"deny-abl-b", "/dev/block/by-name/abl_b", 0},
    {"deny-modem-a", "/dev/block/by-name/modem_a", 0},
    {"deny-boot-a", "/dev/block/by-name/boot_a", 0},
    {"deny-boot-b", "/dev/block/by-name/boot_b", 0},
    {"deny-loop0", "/dev/loop0", 0},
    {"deny-loop1", "/dev/loop1", 0},
    {"allow-char-null", "/dev/null", 1},
    {"allow-regular", "/etc/hostname", 1},
};
int main(void) {
    int i, fail = 0;
    printf("BG === whitelist test begin ===\n");
    for (i = 0; i < (int)(sizeof(tests)/sizeof(tests[0])); i++) {
        int fd = open(tests[i].path, O_RDONLY);
        if (fd >= 0) {
            printf("BG %-18s %-32s OPEN-OK\n", tests[i].label, tests[i].path);
            close(fd);
            if (!tests[i].expect_ok) fail++;
        } else {
            printf("BG %-18s %-32s OPEN-FAIL errno=%d (%s)\n", tests[i].label, tests[i].path, errno, strerror(errno));
            if (tests[i].expect_ok) fail++;
        }
    }
    printf("BG === end fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
