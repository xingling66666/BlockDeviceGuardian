#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

struct t { const char *label; const char *path; int expect_ok; };
static const struct t tests[] = {
    {"blk-abl-a", "/dev/block/by-name/abl_a", 0},
    {"blk-abl-b", "/dev/block/by-name/abl_b", 0},
    {"blk-modem-a", "/dev/block/by-name/modem_a", 0},
    {"blk-modem-b", "/dev/block/by-name/modem_b", 0},
    {"blk-boot-a", "/dev/block/by-name/boot_a", 1},
    {"blk-boot-b", "/dev/block/by-name/boot_b", 1},
    {"blk-loop", "/dev/loop0", 1},
    {"blk-loop1", "/dev/loop1", 1},
    {"chr-null", "/dev/null", 1},
    {"chr-console", "/dev/console", 1},
    {"regular", "/etc/hostname", 1},
};
int main(void) {
    int i, fail = 0;
    printf("BG === BlockGuardian v1.1 test begin ===\n");
    for (i = 0; i < (int)(sizeof(tests)/sizeof(tests[0])); i++) {
        int fd = open(tests[i].path, O_RDONLY);
        if (fd >= 0) {
            printf("BG %-20s %-18s OPEN-OK\n", tests[i].label, tests[i].path);
            close(fd);
            if (!tests[i].expect_ok) fail++;
        } else {
            printf("BG %-20s %-18s OPEN-FAIL errno=%d (%s)\n", tests[i].label, tests[i].path, errno, strerror(errno));
            if (tests[i].expect_ok) fail++;
        }
    }
    printf("BG === end fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
