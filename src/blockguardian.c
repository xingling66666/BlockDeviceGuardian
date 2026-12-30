// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * BlockDeviceGuardian (BDG) (standalone LKM)
 *
 * Deny userspace opens of configured block devices and require the control
 * key to pause or unload.  The boot-time module never touches the boot
 * partition; it is loaded by the Magisk/KernelSU module.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/rcupdate.h>
#include <linux/kdev_t.h>
#include <linux/errno.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/timekeeping.h>
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/dcache.h>
#include <linux/string.h>

#define BG_NAME "blockguardian"
#define BG_DEFAULT_GRACE 0
#define BG_MIN_GRACE 0
#define BG_MAX_GRACE 86400
#define BG_PROC_BUF 512
#define BG_MAX_PROTECTED 192

static int bg_mode;              /* 0=strict, 1=system */
static char *bg_mode_str = "strict";
static int bg_grace_secs = BG_DEFAULT_GRACE;
static bool bg_dry_run;
static bool bg_strict_read = true;   /* default: deny reads too */
static bool bg_protect_all;
static bool bg_armed;
static bool bg_arm_on_load;
static char *bg_protect = "";
static char *bg_keyhash = "";
static unsigned int bg_protected_major[BG_MAX_PROTECTED];
static unsigned int bg_protected_minor[BG_MAX_PROTECTED];
static int bg_protected_count;
static unsigned int bg_system_dev;
static char *bg_bootctl_rule = "";
static unsigned int bg_bootctl_tgid;
static dev_t bg_bootctl_fs, bg_bootctl_disk;
static unsigned long bg_bootctl_ino;

module_param_named(mode, bg_mode_str, charp, 0444);
MODULE_PARM_DESC(mode, "strict (default) or system");
module_param_named(arm, bg_arm_on_load, bool, 0444);
MODULE_PARM_DESC(arm, "arm immediately on load (default 0)");
module_param_named(protect, bg_protect, charp, 0444);
MODULE_PARM_DESC(protect, "protected dev_t list, hex major:minor separated by spaces/commas (empty = allow all block devices)");
module_param_named(system_dev, bg_system_dev, uint, 0444);
MODULE_PARM_DESC(system_dev, "st_dev of the system partition (decimal); system executables on this device may read protected block devices");
module_param_named(bootctl, bg_bootctl_rule, charp, 0400);
MODULE_PARM_DESC(bootctl, "Boot Control HAL tgid:st_dev:inode:disk_major:disk_minor (decimal; empty disables exception)");
module_param_named(grace, bg_grace_secs, int, 0444);
MODULE_PARM_DESC(grace, "boot grace seconds (default 0; 0 = protect immediately)");
module_param_named(protect_all, bg_protect_all, bool, 0444);
MODULE_PARM_DESC(protect_all, "1 = protect every block device except loop devices (major 7); overrides the protect list");
module_param_named(dry_run, bg_dry_run, bool, 0444);
module_param_named(strict_read, bg_strict_read, bool, 0444);
MODULE_PARM_DESC(strict_read, "1 (default) = deny EVERY open (read and write) of a protected block device unless the process is whitelisted; 0 = legacy write-only mode");
MODULE_PARM_DESC(dry_run, "log would-deny but do not deny");
module_param_named(keyhash, bg_keyhash, charp, 0400);
MODULE_PARM_DESC(keyhash, "SHA-256 hex digest of the install-generated control key");

static struct kprobe bg_kp;
static struct kprobe bg_kp_delete;
static bool bg_delete_kp_registered;
static struct proc_dir_entry *bg_proc;
static bool bg_self_ref;
static bool bg_unload_authorized;
static unsigned long long bg_grace_deadline;
static atomic_long_t bg_denied = ATOMIC_LONG_INIT(0);
static atomic_long_t bg_allowed_other = ATOMIC_LONG_INIT(0);
static atomic_long_t bg_allowed_system = ATOMIC_LONG_INIT(0);
static atomic_long_t bg_allowed_read = ATOMIC_LONG_INIT(0);
static atomic_long_t bg_allowed_boot = ATOMIC_LONG_INIT(0);
static atomic_long_t bg_would_deny = ATOMIC_LONG_INIT(0);

static const char *const bg_system_exec_names[] = {
    "init", "vold", "vold_prepare_subdirs", "ueventd",
    "fsck", "fsck.f2fs", "e2fsck",
};

static void __init bg_init_bootctl(void)
{
    unsigned int tgid, fs, maj, min;
    unsigned long ino;
    int n = 0;

    if (!*bg_bootctl_rule)
        return;
    if (sscanf(bg_bootctl_rule, "%u:%u:%lu:%u:%u%n",
               &tgid, &fs, &ino, &maj, &min, &n) != 5 ||
        !n || bg_bootctl_rule[n] || tgid <= 1 || !fs || !ino ||
        !maj || MAJOR(MKDEV(maj, min)) != maj || min > MINORMASK) {
        pr_warn("BlockDeviceGuardian (BDG): invalid bootctl rule; exception disabled\n");
        return;
    }
    bg_bootctl_tgid = tgid;
    bg_bootctl_fs = new_decode_dev(fs); /* userspace stat(2) encoding */
    bg_bootctl_ino = ino;
    bg_bootctl_disk = MKDEV(maj, min);
}

/* Some GPT libraries open O_RDWR even when querying a header. Only allow
 * read-capable opens of this one whole disk by the registered HAL process. */
static bool bg_bootctl_allowed(const struct inode *inode, dev_t dev, fmode_t mode)
{
    return bg_bootctl_tgid && dev == bg_bootctl_disk && (mode & FMODE_READ) &&
           task_tgid_nr(current) == bg_bootctl_tgid &&
           inode->i_sb->s_dev == bg_bootctl_fs && inode->i_ino == bg_bootctl_ino;
}

/*
 * Check the executable under RCU. The Boot Control HAL has a separate,
 * disk-scoped rule and must never enter the general system whitelist.
 * current->comm is untrusted and used for logging only.
 */
static bool bg_exe_allowed(dev_t dev, fmode_t mode)
{
    struct mm_struct *mm = current->mm;
    struct file *exe;
    struct inode *inode;
    const char *name;
    bool ok = false;
    int i;

    if (!mm)
        return true;

    /* PID 1 on Android is the ramdisk /init, whose st_dev is the rootfs,
     * not /system.  Match the pid, not the basename: a basename check can
     * be forged by any process that execs a copy of itself called "init",
     * which would hand it read (and write) access to every block device.
     * /system/bin/init is still covered by the basename list below. */
    if (task_pid_nr(current) == 1)
        return true;

    if (!bg_system_dev)
        return false;

    /* mm->exe_file is published with rcu_assign_pointer() and swapped by
     * execve(); dereferencing it without RCU is a use-after-free. */
    rcu_read_lock();
    exe = rcu_dereference(mm->exe_file);
    if (exe && exe->f_path.dentry) {
        inode = file_inode(exe);
        if (inode && inode->i_sb && bg_bootctl_allowed(inode, dev, mode)) {
            ok = true;
        } else if (inode && inode->i_sb &&
                   (unsigned int)inode->i_sb->s_dev == bg_system_dev) {
            name = (const char *)exe->f_path.dentry->d_name.name;
            for (i = 0; name && i < ARRAY_SIZE(bg_system_exec_names); i++) {
                if (!strcmp(name, bg_system_exec_names[i])) {
                    ok = true;
                    break;
                }
            }
        }
    }
    rcu_read_unlock();
    return ok;
}

static bool bg_is_protected(dev_t dev)
{
    unsigned int major = MAJOR(dev);
    unsigned int minor = MINOR(dev);
    int i;

    if (bg_protect_all)
        return MAJOR(dev) != 7; /* all block devices except loop */

    for (i = 0; i < bg_protected_count; i++) {
        if (bg_protected_major[i] == major && bg_protected_minor[i] == minor)
            return true;
    }
    return false;
}

static long long bg_grace_left(void)
{
    unsigned long long now;

    if (!bg_grace_deadline)
        return -1;
    now = ktime_get_seconds();
    if (now >= bg_grace_deadline)
        return 0;
    return (long long)(bg_grace_deadline - now);
}

static bool bg_write_open(const struct pt_regs *regs)
{
    return (regs->regs[1] & FMODE_WRITE) != 0;
}

static int bg_pre_handler(struct kprobe *p, struct pt_regs *regs)
{
    dev_t dev = (dev_t)regs->regs[0];
    unsigned int major = MAJOR(dev);

    (void)p;

    /* Kernel threads have no user mm; never block internal block I/O. */
    if (!current->mm)
        return 0;

    if (!bg_armed) {
        atomic_long_inc(&bg_allowed_boot);
        return 0;
    }

    if (bg_grace_left() > 0) {
        atomic_long_inc(&bg_allowed_boot);
        return 0;
    }

    if (!bg_is_protected(dev)) {
        atomic_long_inc(&bg_allowed_other);
        return 0;
    }

    /* Deny EVERY userspace open of a protected block device, read or
     * write, unless the caller is one of the whitelisted system binaries
     * (init/vold/ueventd/fsck).  This is what "no open at all" means.
     *
     * The whitelist is not optional: it is the only thing that keeps the
     * storage stack alive.  Without it a single denied vold/fsck/blkid
     * open wedges the storage stack and the device watchdog-reboots.
     *
     * strict_read=0 restores the old write-only behaviour for anyone who
     * really wants read access back; it is no longer the default.
     */
    if (!bg_strict_read && !bg_write_open(regs)) {
        atomic_long_inc(&bg_allowed_read);
        return 0;
    }

    if (bg_exe_allowed(dev, (fmode_t)regs->regs[1])) {
        atomic_long_inc(&bg_allowed_system);
        return 0;
    }

    if (bg_dry_run) {
        atomic_long_inc(&bg_would_deny);
        pr_info_ratelimited("BlockDeviceGuardian (BDG): would deny block open dev=%x major=%u comm=%s\n",
                (unsigned int)dev, major, current->comm);
        return 0;
    }

    atomic_long_inc(&bg_denied);
    /* This runs from the BRK exception handler: IRQs are masked and
     * preemption is disabled, so a synchronous console write blocks the
     * CPU with interrupts off.  An unthrottled pr_info per denial turns a
     * retrying process into a printk storm / hard lockup. */
    pr_info_ratelimited("BlockDeviceGuardian (BDG): denied block open dev=%x major=%u comm=%s\n",
            (unsigned int)dev, major, current->comm);
    regs->regs[0] = (unsigned long)-EPERM;
    regs->pc = regs->regs[30];
    return 1;
}

/* copy_from_user_nofault() is not in the GKI module symbol list (insmod
 * fails with "Unknown symbol copy_from_user_nofault"), so provide the
 * same semantics locally.  __get_user() is an inline accessor that is
 * compiled into the module: it never sleeps and never oopses on a bad
 * pointer, it just reports -EFAULT. */
static int bg_copy_from_user_nofault(void *dst, const void __user *src, size_t size)
{
    u8 *d = (u8 *)dst;
    const u8 __user *s = (const u8 __user *)src;
    size_t i;
    int ret = 0;

    if (!access_ok(s, size))
        return -EFAULT;

    pagefault_disable();
    for (i = 0; i < size; i++) {
        if (__get_user(d[i], s + i)) {
            ret = -EFAULT;
            break;
        }
    }
    pagefault_enable();
    return ret;
}

/* Only __arm64_sys_delete_module is hooked here.  It is a rare syscall,
 * not a VFS hot path, so this does not interfere with normal file I/O.
 * Without the key the module also holds its own reference, which makes
 * plain rmmod fail with EBUSY before this hook is even reached. */
static int bg_delete_module_pre(struct kprobe *p, struct pt_regs *regs)
{
    struct pt_regs *sysregs = (struct pt_regs *)regs->regs[0];
    const char __user *uname;
    char name[64] = {0};

    (void)p;
    if (!sysregs)
        return 0;
    uname = (const char __user *)sysregs->regs[0];
    if (!uname)
        return 0;
    /* This handler runs from the BRK exception with IRQs masked and
     * preemption disabled.  A faulting user access would take mmap_lock
     * and sleep in atomic context ("scheduling while atomic"), which can
     * deadlock the CPU.  bg_copy_from_user_nofault() neither sleeps nor
     * oopses on a bad pointer; it just reports -EFAULT. */
    if (bg_copy_from_user_nofault(name, uname, sizeof(name) - 1))
        return 0;
    name[sizeof(name) - 1] = '\0';
    if (strncmp(name, BG_NAME, sizeof(BG_NAME) - 1))
        return 0;
    if (bg_unload_authorized)
        return 0;

    regs->regs[0] = (unsigned long)-EPERM;
    regs->pc = regs->regs[30];
    return 1;
}

/* Minimal SHA-256 for the control key.  The GKI kernel used by the target
 * device does not export crypto/sha2 symbols to modules, so keep this
 * self-contained instead of depending on a non-exported symbol. */
struct bg_sha256_ctx {
    u32 state[8];
    u64 bitlen;
    u8 data[64];
    u32 datalen;
};

static const u32 bg_sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define BG_ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define BG_CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define BG_MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BG_EP0(x) (BG_ROR(x, 2) ^ BG_ROR(x, 13) ^ BG_ROR(x, 22))
#define BG_EP1(x) (BG_ROR(x, 6) ^ BG_ROR(x, 11) ^ BG_ROR(x, 25))
#define BG_SIG0(x) (BG_ROR(x, 7) ^ BG_ROR(x, 18) ^ ((x) >> 3))
#define BG_SIG1(x) (BG_ROR(x, 17) ^ BG_ROR(x, 19) ^ ((x) >> 10))

static void bg_sha256_transform(struct bg_sha256_ctx *ctx, const u8 *data)
{
    u32 a, b, c, d, e, f, g, h, t1, t2, w[64];
    int i;

    for (i = 0; i < 16; i++)
        w[i] = ((u32)data[i * 4] << 24) | ((u32)data[i * 4 + 1] << 16) |
               ((u32)data[i * 4 + 2] << 8) | (u32)data[i * 4 + 3];
    for (i = 16; i < 64; i++)
        w[i] = BG_SIG1(w[i - 2]) + w[i - 7] + BG_SIG0(w[i - 15]) + w[i - 16];

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];
    for (i = 0; i < 64; i++) {
        t1 = h + BG_EP1(e) + BG_CH(e, f, g) + bg_sha256_k[i] + w[i];
        t2 = BG_EP0(a) + BG_MAJ(a, b, c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void bg_sha256_init(struct bg_sha256_ctx *ctx)
{
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
}

static void bg_sha256_update(struct bg_sha256_ctx *ctx, const u8 *data, u32 len)
{
    u32 i;

    for (i = 0; i < len; i++) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            bg_sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void bg_sha256_final(struct bg_sha256_ctx *ctx, u8 *out)
{
    u32 i = ctx->datalen;
    int j;

    if (i < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56)
            ctx->data[i++] = 0;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64)
            ctx->data[i++] = 0;
        bg_sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += (u64)ctx->datalen * 8;
    for (j = 0; j < 8; j++)
        ctx->data[63 - j] = (u8)(ctx->bitlen >> (j * 8));
    bg_sha256_transform(ctx, ctx->data);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (u8)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (u8)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (u8)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (u8)ctx->state[i];
    }
}

static void bg_sha256(const u8 *data, u32 len, u8 *out)
{
    struct bg_sha256_ctx ctx;

    bg_sha256_init(&ctx);
    bg_sha256_update(&ctx, data, len);
    bg_sha256_final(&ctx, out);
}

static bool bg_key_matches(const char *key)
{
    u8 hash[32];
    char hex[65];
    int i;

    if (!*key || !bg_keyhash || strlen(bg_keyhash) != 64)
        return false;
    bg_sha256((const u8 *)key, strlen(key), hash);
    for (i = 0; i < 32; i++)
        snprintf(hex + i * 2, 3, "%02x", hash[i]);
    hex[64] = '\0';
    return !strcmp(hex, bg_keyhash);
}

static ssize_t bg_proc_read(struct file *file, char __user *buf, size_t count,
                            loff_t *ppos)
{
    char tmp[BG_PROC_BUF];
    int len;

    len = snprintf(tmp, sizeof(tmp),
                   "BlockDeviceGuardian (BDG) 0.9.7: enabled=%d armed=%d mode=%s dry_run=%d strict_read=%d protect_all=%d grace=%d left=%lld protect=%d system_dev=%u bootctl_pid=%u bootctl_disk=%u:%u rmmod_locked=%d unload_authorized=%d denied=%ld other_allowed=%ld system_allowed=%ld read_allowed=%ld boot_allowed=%ld would_deny=%ld hook=blkdev_get_by_dev\n",
                   1, bg_armed ? 1 : 0,
                   bg_mode == 1 ? "system(exe-whitelist)" : "strict(exe-whitelist)",
                   bg_dry_run ? 1 : 0, bg_strict_read ? 1 : 0, bg_protect_all ? 1 : 0,
                   bg_grace_secs, bg_grace_left(),
                   bg_protected_count, bg_system_dev, bg_bootctl_tgid,
                   MAJOR(bg_bootctl_disk), MINOR(bg_bootctl_disk), bg_self_ref ? 1 : 0,
                   bg_unload_authorized ? 1 : 0,
                   atomic_long_read(&bg_denied),
                   atomic_long_read(&bg_allowed_other),
                   atomic_long_read(&bg_allowed_system),
                   atomic_long_read(&bg_allowed_read),
                   atomic_long_read(&bg_allowed_boot),
                   atomic_long_read(&bg_would_deny));
    if (len < 0)
        return -EINVAL;
    /* snprintf() returns the untruncated length; simple_read_from_buffer()
     * would otherwise copy past the end of this stack buffer. */
    if (len >= sizeof(tmp))
        len = sizeof(tmp) - 1;
    return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t bg_proc_write(struct file *file, const char __user *buf,
                             size_t count, loff_t *ppos)
{
    char cmd[BG_PROC_BUF];
    size_t n;

    (void)file;
    (void)ppos;
    if (count == 0)
        return 0;
    if (count >= sizeof(cmd))
        return -EINVAL;
    if (copy_from_user(cmd, buf, count))
        return -EFAULT;
    cmd[count] = '\0';
    n = strlen(cmd);
    if (n != count)
        return -EINVAL;
    while (n && (cmd[n - 1] == '\n' || cmd[n - 1] == '\r'))
        cmd[--n] = '\0';

    if (!strcmp(cmd, "status"))
        return count;
    if (!strcmp(cmd, "arm")) {
        bg_armed = true;
        return count;
    }
    if (!strcmp(cmd, "disarm") || !strcmp(cmd, "off"))
        return -EPERM;
    if (!strncmp(cmd, "disarm ", 7)) {
        if (!bg_key_matches(cmd + 7))
            return -EPERM;
        bg_armed = false;
        return count;
    }
    if (!strcmp(cmd, "reset")) {
        atomic_long_set(&bg_denied, 0);
        atomic_long_set(&bg_allowed_other, 0);
        atomic_long_set(&bg_allowed_system, 0);
        atomic_long_set(&bg_allowed_boot, 0);
        atomic_long_set(&bg_would_deny, 0);
        return count;
    }
    if (!strncmp(cmd, "unload ", 7)) {
        const char *key = cmd + 7;

        if (!bg_key_matches(key))
            return -EPERM;
        bg_unload_authorized = true;
        if (bg_self_ref) {
            bg_self_ref = false;
            module_put(THIS_MODULE);
        }
        return count;
    }
    return -EINVAL;
}

static const struct proc_ops bg_proc_ops = {
    .proc_read = bg_proc_read,
    .proc_write = bg_proc_write,
};

static int __init bg_init(void)
{
    int ret;

    if (!strcmp(bg_mode_str, "strict"))
        bg_mode = 0;
    else if (!strcmp(bg_mode_str, "system"))
        bg_mode = 1;
    else {
        pr_err("BlockDeviceGuardian (BDG): invalid mode '%s' (use system or strict)\n", bg_mode_str);
        return -EINVAL;
    }

    if (bg_grace_secs < BG_MIN_GRACE) {
        pr_warn("BlockDeviceGuardian (BDG): grace=%d too small, clamping to %d s\n",
                bg_grace_secs, BG_MIN_GRACE);
        bg_grace_secs = BG_MIN_GRACE;
    }
    if (bg_grace_secs > BG_MAX_GRACE) {
        pr_warn("BlockDeviceGuardian (BDG): grace=%d too large, clamping to %d s\n",
                bg_grace_secs, BG_MAX_GRACE);
        bg_grace_secs = BG_MAX_GRACE;
    }

    bg_grace_deadline = ktime_get_seconds() + bg_grace_secs;
    bg_armed = bg_arm_on_load;
    bg_init_bootctl();

    {
        char *p = bg_protect;
        while (*p && bg_protected_count < BG_MAX_PROTECTED) {
            unsigned int maj, min;
            int consumed = 0;
            while (*p == ' ' || *p == '\t' || *p == ',')
                p++;
            if (!*p)
                break;
            if (sscanf(p, "%x:%x%n", &maj, &min, &consumed) != 2 || consumed <= 0) {
                pr_warn("BlockDeviceGuardian (BDG): bad protect entry near '%s'\n", p);
                break;
            }
            bg_protected_major[bg_protected_count] = maj;
            bg_protected_minor[bg_protected_count] = min;
            bg_protected_count++;
            p += consumed;
        }
    }

    bg_kp.symbol_name = "blkdev_get_by_dev";
    bg_kp.pre_handler = bg_pre_handler;
    ret = register_kprobe(&bg_kp);
    if (ret) {
        pr_err("BlockDeviceGuardian (BDG): register_kprobe(blkdev_get_by_dev) failed: %d\n", ret);
        return ret;
    }

    bg_kp_delete.symbol_name = "__arm64_sys_delete_module";
    bg_kp_delete.pre_handler = bg_delete_module_pre;
    ret = register_kprobe(&bg_kp_delete);
    if (ret) {
        pr_warn("BlockDeviceGuardian (BDG): register_kprobe(__arm64_sys_delete_module) failed: %d\n", ret);
    } else {
        bg_delete_kp_registered = true;
    }

    bg_proc = proc_create(BG_NAME, 0600, NULL, &bg_proc_ops);
    if (!bg_proc) {
        pr_err("BlockDeviceGuardian (BDG): proc_create failed\n");
        unregister_kprobe(&bg_kp);
        if (bg_delete_kp_registered)
            unregister_kprobe(&bg_kp_delete);
        return -ENOMEM;
    }

    /* Keep a self-reference so ordinary rmmod cannot unload us.  The
     * control key path drops it just before the authorized rmmod. */
    if (try_module_get(THIS_MODULE))
        bg_self_ref = true;
    else
        pr_warn("BlockDeviceGuardian (BDG): try_module_get(THIS_MODULE) failed; delete_module hook still active\n");

    pr_info("BlockDeviceGuardian (BDG): active, hook=blkdev_get_by_dev protect=%d protect_all=%d system_dev=%u grace=%ds dry_run=%d rmmod_locked=%d\n",
            bg_protected_count, bg_protect_all ? 1 : 0, bg_system_dev, bg_grace_secs, bg_dry_run ? 1 : 0,
            bg_self_ref ? 1 : 0);
    return 0;
}

static void __exit bg_exit(void)
{
    proc_remove(bg_proc);
    unregister_kprobe(&bg_kp);
    if (bg_delete_kp_registered)
        unregister_kprobe(&bg_kp_delete);
    pr_info("BlockDeviceGuardian (BDG): unloaded, denied=%ld other_allowed=%ld system_allowed=%ld\n",
            atomic_long_read(&bg_denied), atomic_long_read(&bg_allowed_other),
            atomic_long_read(&bg_allowed_system));
}

module_init(bg_init);
module_exit(bg_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("BlockDeviceGuardian (BDG)");
MODULE_DESCRIPTION("Protect critical block devices and require a key for rmmod");
MODULE_VERSION("1.7.0");
