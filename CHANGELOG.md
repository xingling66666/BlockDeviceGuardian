# Changelog

## 0.9.4

- 新增 KernelSU WebUI：状态查看、配置修改、Arm/Disarm、卸载/OTA、最近拒绝日志按进程聚合。
- 新增远程更新（updateJson），管理器可自动检查新版本。
- 保护策略与 0.9.3 一致：除 loop 外所有块设备任何打开都拒绝，白名单 init/vold/ueventd/fsck。
