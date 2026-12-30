# BlockDeviceGuardian (BDG)

KernelSU / Magisk 模块，加载独立 LKM，不修改 boot 分区，不依赖 KPM / KernelPatch。

Telegram频道：[点我进频道](https://t.me/BlockDeviceGuardian)

## 工作方式

- **不在开机阶段加载。** `post-fs-data.sh` 只清理旧版 `/data/adb/post-fs-data.d/Aa0.sh` 和旧版 `service.sh` 启动器，不会 insmod。
- 由 `boot-completed.sh` 在开机完成后直接执行 `control.sh load` 并 `arm`。不检测 Launcher，也没有固定 `sleep N` 启动延时。加载时可选用 `dumpsys --pid` 识别 Boot Control HAL，识别失败不影响启动保护。
- 旧的 `service.sh` 不再打包；升级时 `post-fs-data.sh` 会删除残留在模块目录里的旧文件，避免它继续等待桌面。
- 加载后保护**除 loop 设备以外的所有块设备**，**任何打开操作都拦**：任何用户进程以读或写方式打开非 loop 块设备都返回 `EPERM`（errno=1），不再区分读写。loop 设备、字符设备、普通文件不拦。
- 系统进程白名单（`init`/`vold`/`vold_prepare_subdirs`/`ueventd`/`fsck`/`fsck.f2fs`/`e2fsck`）可以读写受保护设备，避免 vold/fsck 被拒绝后把存储栈卡死。取不到 `system_dev` 时拒绝加载。
- **Boot Control HAL 单独放行**：加载时查询已注册的 `android.hardware.boot.IBootControl/default`，核对可执行文件所在目录、文件系统设备号和 inode。内核只允许这个进程（TGID）及其线程以只读或读写方式打开当前 `boot_a` 或 `boot_b` 所在的整盘，不额外放行分区节点或其他磁盘。部分高通 GPT 实现查询分区表也用 `O_RDWR`；这是整盘读写权限，并非只允许读 GPT 扇区。`comm` 只用于日志，不用于鉴权。
- 内核线程（`current->mm == NULL`）不拦，避免内核自己的块 I/O 被误伤。
- 拒绝日志使用 `pr_info_ratelimited` 限流：拒绝路径跑在 BRK 异常处理里（关中断、禁抢占），无限流的 `printk` 会把一次拒绝放大成硬卡死。
- 模块加载后持有自身引用，普通 `rmmod` 返回 `EPERM`。暂停和卸载均由内核校验控制密钥；暂停不会解除卸载锁。

这意味着加载后，白名单外的 `dd`、`mount`、`blkid`、OTA、USB 存储挂载等对受保护块设备的打开都会被拒绝，读写都一样。由于模块在开机完成后才加载，开机阶段本身也不会被波及。

## 安装 / 检查

安装或升级时请保存安装界面仅显示一次的新控制密钥，然后重启设备以加载新版内核模块。开机完成后检查：

```sh
su -c 'cat /proc/blockguardian'
su -c '/data/adb/modules/blockguardian/control.sh status'
```

`armed=1`、`protect_all=1` 才表示保护已生效。状态里的 `denied` 是已拒绝的块设备打开次数。

`bootctl_pid` 和 `bootctl_disk` 分别显示加载时识别的 Boot Control HAL 进程号和整盘主次设备号。若无法核实服务或磁盘，则显示 `0` 和 `0:0`，不启用例外。服务重启更换 PID 后需重新加载模块才能匹配新进程。

## WebUI

在 KernelSU / APatch 管理器的模块页打开 WebUI。界面支持浅色、深色和跟随系统三种主题。

- **概览**：查看保护状态、实际和模拟拦截次数、保护范围及密钥状态。暂停保护（Disarm）须输入与卸载相同的控制密钥；恢复保护（Arm）无需密钥。可加载模块和检测 KMI。默认每 5 秒刷新一次。
- **配置**：编辑 `PROTECT_ALL`、`STRICT_READ`、`DRY_RUN`、`MODE` 和 `GRACE`，刷新不会覆盖未保存的修改。模块已加载时配置锁定。卸载和 OTA 操作需在确认框中输入密钥，界面不保存、不回显密钥。
- **日志**：按进程汇总最近的实际和模拟拦截记录，查看原始状态及上一次操作结果。

`webroot/` 随模块完整打包，无需前端构建或联网。`vendor/mdui/` 中的 `mdui.css`、`mdui.global.js` 和 MIT 许可证来自 [mdui 2.1.5](https://www.npmjs.com/package/mdui/v/2.1.5)。在普通浏览器中打开 `webroot/index.html` 只会显示连接指南，不会执行模块命令。

Magisk 本体没有 WebUI 入口，可用 KSUWebUIStandalone / MMRL 打开同一页面，
或继续用 `control.sh` 命令行。

```sh
# 暂停：按提示输入控制密钥，也可用 disarm <key> 传入
su -c '/data/adb/modules/blockguardian/control.sh disarm'
# 恢复：无需密钥
su -c '/data/adb/modules/blockguardian/control.sh arm'
```

## 配置

默认 `config.conf`：

```sh
MODE=strict
GRACE=0
DRY_RUN=0
STRICT_READ=1
PROTECT_ALL=1
```

- `PROTECT_ALL=1`：保护所有块设备（loop 除外），`protect.list` 不参与；`system_dev` 必须能取到，否则拒绝加载。
- `PROTECT_ALL=0`：退回旧版 `protect.list` 名单模式；此时 `system_dev` 取不到会拒绝加载（避免无白名单地拦设备）。
- `STRICT_READ=1`（默认）：读、写打开都要过白名单，非系统进程读受保护设备同样返回 `EPERM`。改成 `0` 才回到旧的「只拦写」行为，属于降级开关。
- `DRY_RUN=1`：只记录 `would_deny`，不实际拒绝，便于观察。
- `GRACE=N`：模块加载后额外放行 N 秒（默认 0，不建议在 0.9.3 使用）。

修改 `config.conf` 后需要卸载再加载，或重启让 `boot-completed.sh` 重新读取。现在 `control.sh load` / `reload` 会直接加载并 arm，`unload` 后再 `load` 不需要额外执行 `arm`。

## OTA 模式

OTA 前用安装时显示的密钥卸载并禁用：

```sh
su -c '/data/adb/modules/blockguardian/control.sh ota <key>'
```

成功后模块立即 unload，并写入 `disable` 文件；`boot-completed.sh` 看到 `disable` 会直接退出，不再加载。需要手动在 root 管理器里启用（删除 `disable`）后，下次开机完成时才会重新加载。

## 防误删 / 防 rmmod

- 普通 `rmmod blockguardian` 返回 `EPERM`；`__arm64_sys_delete_module` 也被单独 hook。
- 在线卸载必须输入安装时生成的密钥；模块目录只保存 SHA-256 摘要，不保存明文。
- 密钥丢失只能进 KernelSU 安全模式或 recovery 删除模块目录。

## 故障恢复

如果加载后系统异常：

1. KernelSU 安全模式禁用 BlockDeviceGuardian (BDG)；或
2. recovery 删除 `/data/adb/modules/blockguardian` 和 `/data/adb/post-fs-data.d/Aa0.sh` 后重启。

`uninstall.sh` 会尝试清理旧版 `Aa0.sh`；模块正在运行时先 `control.sh unload` 输入密钥。

## GitHub Actions

`.github/workflows/build.yml` 提供多 KMI 自动构建：

- 矩阵：`android12-5.10`、`android13-5.10`、`android13-5.15`、`android14-5.15`、`android14-6.1`、`android15-6.6`；
- 每个 KMI 在对应 `ghcr.io/ylarod/ddk` 容器里编译；
- push `main`、PR、手动触发都会构建并上传 workflow artifact；
- push `v*` 标签时自动打包 `dist/BlockDeviceGuardian-<version>.zip` 并上传到 GitHub Releases。

本地单 KMI 构建可以直接：

```sh
KDIR=/opt/ddk/kdir/android14-6.1 KMI=android14-6.1 ./build-ko-ddK.sh
```

## 构建

```sh
./build-ko.sh
./build.sh
```

`build-ko.sh` 用 `/opt/ddk/kdir/android14-6.1` 构建当前 KMI 的 KO；不同 KMI 需要分别构建并在 `kmi/` 下提供对应文件名。

**`kmi/` 目录不提交预编译产物。** KO 必须用与目标设备同款的 GKI 内核头文件编译：内核模块里的 `struct module` 布局必须和设备内核逐字节一致（android14-6.1 GKI 上是 1088 字节），用 vanilla 内核源码编出来的模块即使 vermagic 相同，加载时也会越界写坏内存。因此 KO 一律由 CI 的 DDK 容器产出。

发布流程：先提交版本号、更新清单和变更记录，再推送带 `v` 前缀的版本标签：

```sh
tag="v$(sed -n 's/^version=//p' module.prop)"
git tag "$tag"
git push origin "refs/tags/$tag"
```

CI 会在 6 个 KMI 的 DDK 容器里各编一份 KO，打包成 `dist/BlockDeviceGuardian-<version>.zip` 并发到 Releases。确认安装包可下载后再执行 `git push origin main`，使管理器获取新的更新清单。刷机只装 Release 里的 zip，不要用仓库工作区里的产物。

## 版本

- 0.9.0-beta：全块设备保护、EPERM、boot-completed 加载、无 Launcher 检测、无固定 sleep、移除旧 Aa0/service.sh。
- 0.9.1：修复加载后卡死/强制重启。`protect_all=1` 不再短路掉读放行和系统进程白名单（原实现把这两道闸门变成死代码，vold/fsck 被拒后连锁卡住存储栈）；拒绝日志改为限流；`bg_exe_allowed()` 用 RCU 读 `mm->exe_file`；`__arm64_sys_delete_module` 钩子在原子上下文里改用不触发缺页的用户拷贝；`/proc` 读取修正 `snprintf` 截断长度。
- 0.9.2：修复 0.9.1 的 `insmod` 失败（`Unknown symbol copy_from_user_nofault`）。0.9.1 的 `__arm64_sys_delete_module` 钩子调用了 `copy_from_user_nofault()`，该符号不在 GKI 导出给模块的符号表里，导致 6 个 KMI 的 KO 全部加载失败、模块从未生效。现改为模块内自带的 `bg_copy_from_user_nofault()`：用内联 `__get_user()` 在 `pagefault_disable()` 区间逐字节拷贝，既不睡也不 oops，语义与 nofault 版本一致，且不引入任何外部符号。
- 0.9.3：把默认策略改回「任何打开都拦」。0.9.1 为了让卡死的机型能开机，把 `protect_all=1` 降级成只拦写、读放行，这个改动没有经过确认，属于越权改需求。0.9.3 起 `strict_read` 默认为 1：读、写打开一律 `EPERM`，只有 init/vold/ueventd/fsck 白名单放行；`STRICT_READ=0` 保留为显式降级开关。因为连读都拦，`PROTECT_ALL=1` 时 `system_dev` 取不到会直接拒绝加载。

- 0.9.4：新增 KernelSU WebUI（状态查看、配置修改、Arm/Disarm、卸载/OTA、最近拒绝日志按进程聚合）；保护策略与 0.9.3 一致。
- 0.9.5：新增远程更新（updateJson）。
- 0.9.6：使用 MDUI 2 重做离线 WebUI，改进状态显示、配置编辑和拦截日志，统一发布版本信息。内核保护策略不变。
- 0.9.7：修复无需密钥即可暂停保护的问题，内核统一校验暂停请求，恢复仍免密。

## License

This project is licensed under the **GNU Affero General Public License v3.0 or later (AGPL-3.0-or-later)**. See [LICENSE](LICENSE).
