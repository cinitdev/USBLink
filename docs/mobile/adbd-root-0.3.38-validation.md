# Mobile 0.3.38 · K40 adbd 启动修复

日期：2026-11-22。本地修复包，未发布 GitHub。

## 真机原因

用户已自行在 K40（M2012K11AC／Android 12／APatch 11282）安装 0.3.37 并再次手动开启 Root。此次仅只读检查，没有再次安装、触发 Root 或重启 adbd。

内核日志：

```text
avc: denied { nosuid_transition } for comm="init" scontext=u:r:init:s0 tcontext=u:r:adbd:s0 tclass=process2 permissive=0
init: cannot execv('/apex/com.android.adbd/bin/adbd') ... Permission denied
init: Service 'adbd' ... exited with status 127
```

实际 `/dev` 为 `rw,nosuid,relatime`，原 adbd APEX 为 `ro,nodev,noatime`。旧适配从 `/dev/usblink-adbd-v3/<token>` bind 目录时继承了 nosuid；init 进入 adbd 安全域因此被拒绝，八秒确认结束后进入原有恢复路径。检查时已经恢复 UID 2000／`u:r:adbd:s0`，没有存留本次注入挂载。

## 修复

- 原 APEX 若带 nosuid/noexec，拒绝该兼容路径，不覆盖 ROM 自己的限制。
- 新建 bind 后，先核对源 inode 与挂载 ID，再仅对此自有别名执行 `MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOATIME`；回读确认只读、nodev、没有 nosuid/noexec，并再次核对归属。
- `/dev` 原挂载不重挂，写入配置仍通过 root 私有源目录完成。修复不添加 nosuid_transition 允许策略，不关闭 SELinux，不修改系统分区或 RSA。
- 重挂／回读失败时撤销自己的挂载；启用注入前再次检查可执行挂载条件。没有自动重试开启或 USB 挂载。

## 验证边界

WSL Debian 的隔离 Linux 挂载命名空间回归已通过：复现 tmpfs nosuid 继承，并验证修复后原挂载不变、别名只读、配置更新可见以及正常解除挂载。脚本为 `mobile/native/tests/run-bind-flags.sh`，执行的是生产代码共用的 `bind_flags.hpp`；不挂载手机或 WSL 的系统目录。

Android ARM64 原生组件、Java/DEX 与 WebUI 编译通过，ZIP 内版本、原生程序与源码许可、SHA256 核对通过。输出 `release/USBLink-Mobile-0.3.38-usb-adb-arm64.zip`，SHA256 为 `f28ecddf315afd661535f85b64e56745436dba14cca8b716c5f3dd5bebcba490`。WebUI 将 adbd Root 控件置于首页调试分组首行，并移除共享卡片的重复远程连接入口。

后续记录：用户自行在 K40（Android 12／APatch）和 K70（Android 15／KernelSU）安装并开启 Root 后，已只读确认真实 adbd UID 0、模块所有权及不带 su 的 adb shell UID 0。K40 使用 portable，K70 使用 KSU 原生能力；两台观察时均保留 SELinux Enforcing 和 RSA。未验证关闭恢复、Root push/pull 或安装，不据此宣称其他 ROM／管理器兼容。首页重排的同版本包没有再刷入验证。
