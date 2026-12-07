#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

static int check(const char *label, const char *path, int flags, int expect_ok)
{
    int fd = open(path, flags);
    if (fd >= 0) {
        printf("BG %-24s %-32s OPEN-OK\n", label, path);
        close(fd);
        return expect_ok ? 0 : 1;
    }
    printf("BG %-24s %-32s OPEN-FAIL errno=%d (%s)\n",
           label, path, errno, strerror(errno));
    return expect_ok ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "user";
    int fail = 0;

    printf("BG === exe whitelist test (%s) begin ===\n", mode);
    if (!strcmp(mode, "system")) {
        /* A real system executable may read a protected disk, but never write it. */
        fail += check("system-read-abl", "/dev/block/by-name/abl_a", O_RDONLY, 1);
        fail += check("system-write-abl", "/dev/block/by-name/abl_a", O_WRONLY, 0);
        fail += check("system-write-modem", "/dev/block/by-name/modem_a", O_WRONLY, 0);
        fail += check("system-read-boot", "/dev/block/by-name/boot_a", O_RDONLY, 1);
    } else {
        /* A normal process (including a root script) is denied both read and write. */
        fail += check("user-read-abl", "/dev/block/by-name/abl_a", O_RDONLY, 0);
        fail += check("user-write-abl", "/dev/block/by-name/abl_a", O_WRONLY, 0);
        fail += check("user-read-modem", "/dev/block/by-name/modem_a", O_RDONLY, 0);
        fail += check("user-write-modem", "/dev/block/by-name/modem_a", O_WRONLY, 0);
        fail += check("user-read-boot", "/dev/block/by-name/boot_a", O_RDONLY, 1);
    }
    printf("BG === exe whitelist end fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
