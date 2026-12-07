#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>

static int fail;

static void expect_fail(const char *label, int rc)
{
    if (rc < 0) {
        printf("BG self %-24s DENY errno=%d (%s)\n", label, errno, strerror(errno));
    } else {
        printf("BG self %-24s UNEXPECTED-ALLOW\n", label);
        fail++;
    }
}

static void expect_ok(const char *label, int rc)
{
    if (rc >= 0) {
        printf("BG self %-24s ALLOW\n", label);
    } else {
        printf("BG self %-24s UNEXPECTED-DENY errno=%d (%s)\n", label, errno, strerror(errno));
        fail++;
    }
}

int main(void)
{
    const char *mod = "/data/adb/modules/blockguardian";
    char p[256];
    int fd;

    printf("BG === BlockGuardian self-protection test begin ===\n");

    snprintf(p, sizeof(p), "%s/control.sh", mod);
    fd = open(p, O_WRONLY);
    expect_fail("write control.sh", fd);
    if (fd >= 0) close(fd);

    snprintf(p, sizeof(p), "%s/module.prop", mod);
    fd = open(p, O_WRONLY);
    expect_fail("write module.prop", fd);
    if (fd >= 0) close(fd);

    snprintf(p, sizeof(p), "%s/control.sh", mod);
    fd = open(p, O_RDONLY);
    expect_ok("read control.sh", fd);
    if (fd >= 0) close(fd);

    snprintf(p, sizeof(p), "%s/module.prop", mod);
    expect_fail("unlink module.prop", unlink(p));

    snprintf(p, sizeof(p), "%s/newdir", mod);
    expect_fail("mkdir module/newdir", mkdir(p, 0755));

    expect_fail("rename module.prop", rename("/data/adb/modules/blockguardian/module.prop", "/data/adb/modules/blockguardian/module.prop.renamed"));

    expect_fail("rmdir module dir", rmdir(mod));

    snprintf(p, sizeof(p), "%s/control.sh", mod);
    expect_fail("truncate control.sh", truncate(p, 0));

    expect_fail("unlink Aa0.sh", unlink("/data/adb/post-fs-data.d/Aa0.sh"));

    fd = open("/data/adb/blockguardian/outside-ok", O_CREAT|O_WRONLY, 0644);
    expect_ok("create outside module", fd);
    if (fd >= 0) close(fd);

    expect_fail("rmmod blockguardian", (int)syscall(SYS_delete_module, "blockguardian", 0));

    printf("BG === end self fail=%d ===\n", fail);
    return fail ? 1 : 0;
}
