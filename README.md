# BlockDeviceGuardian (BDG)

KernelSU / Magisk 模块，加载独立 LKM，不修改 boot 分区，不依赖 KPM / KernelPatch。

## 0.9.0-beta 工作方式

- **不在开机阶段加载。** `post-fs-data.sh` 只清理旧版 `/data/adb/post-fs-data.d/Aa0.sh` 和旧版 `service.sh` 启动器，不会 insmod。
- 由 `boot-completed.sh` 在开机完成后直接执行 `control.sh load` 并 `arm`。不再检测 Launcher，不依赖 `dumpsys`，也没有固定 `sleep N` 启动延时。
- 旧的 `service.sh` 不再打包；升级时 `post-fs-data.sh` 会删除残留在模块目录里的旧文件，避免它继续等待桌面。
- 加载后保护**除 loop 设备以外的所有块设备**：任何用户进程打开非 loop 块设备（读或写）都返回 `EPERM`（errno=1）。loop 设备、字符设备、普通文件不拦。
- 内核线程（`current->mm == NULL`）不拦，避免内核自己的块 I/O 被误伤。
- 模块加载后持有自身引用，普通 `rmmod` 返回 `EPERM`；只有 `control.sh unload <key>` 输入正确密钥才允许卸载。

这意味着加载后 `dd`、`mount`、`blkid`、OTA、USB 存储挂载等直接访问块设备的操作都会被拒绝，这是“保护所有块设备”的预期代价。由于模块在开机完成后才加载，正常开机流程不受影响。

## 安装 / 检查

安装 zip 后重启。开机完成后模块才会加载，然后：

```sh
su -c 'cat /proc/blockguardian'
su -c '/data/adb/modules/blockguardian/control.sh status'
```

`armed=1`、`protect_all=1` 才表示保护已生效。状态里的 `denied` 是已拒绝的块设备打开次数。

## 配置

默认 `config.conf`：

```sh
MODE=strict
GRACE=0
DRY_RUN=0
STRICT_READ=0
PROTECT_ALL=1
```

- `PROTECT_ALL=1`：保护所有块设备（loop 除外），`protect.list` 不参与。
- `PROTECT_ALL=0`：退回旧版 `protect.list` 名单模式；此时才需要 `system_dev` 和系统进程读白名单。
- `DRY_RUN=1`：只记录 `would_deny`，不实际拒绝，便于观察。
- `GRACE=N`：模块加载后额外放行 N 秒（默认 0，不建议在 0.9.0-beta 使用）。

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

当前 `kmi/` 内包含：
- `blockguardian-android14-6.1-arm64.ko`：通用 android14-6.1 构建
- `blockguardian-6.1.138-android14-11-g0c3d559bcd85-ab14529422-android14-6.1-arm64.ko`
- `blockguardian-6.1.157-android14-11-g78a0a76cd7b7-ab15497637-android14-6.1-arm64.ko`（2026-12-07 OTA 后内核）

## 版本

- 0.9.0-beta：全块设备保护、EPERM、boot-completed 加载、无 Launcher 检测、无固定 sleep、移除旧 Aa0/service.sh。

## License

This project is licensed under the **GNU Affero General Public License v3.0 or later (AGPL-3.0-or-later)**. See [LICENSE](LICENSE).
