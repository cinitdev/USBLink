# adbd Root 原生兼容层

仅支持 Android 12+ / ARM64 动态链接 APEX adbd；须由 Java 控制器进行显式授权、
单次重启、真实进程核验与持久操作日志。不要把 ELF 编译成功当作真机切换验证。

`adbd-root-bridge` 命令（均为本地 Root 调用）:

- `probe <pid:startTicks> <manager>`：只读检查，manager 为 `ksu` / `apatch` / `magisk`。
- `prepare <token> <pid:startTicks> <manager>`：检查普通 adbd、命名空间、认证与动态 ELF，
  准备副本和定向 SELinux 规则，建立暂时关闭注入的自有 bind 挂载。
- `enable <token> <pid:startTicks>`：核验原进程仍未改变，仅启用私有启动配置。
- `disable <token>`：仅关闭私有启动配置，不更改外部属性。
- `detach <token>`：仅撤销自有顶层 bind 挂载，保留恢复记录和运行副本。
- `status <token>`：只读返回所有权、挂载、配置、进程身份、UID 和预加载库观察。
- `remove <token>`：要求注入关闭，无自有挂载和仍使用运行副本的进程，清除私有目录。

token 为 Java 提前持久化的 32 位小写十六进制随机值，运行数据在
`/dev/usblink-adbd-v3/<token>`。旧 v1/v2 记录不会被读取或复用。

开启顺序：写 Java 日志 → prepare → enable → 一次重启 → 确认新身份、UID 0、
本次库已加载和匹配的管理器安全域。关闭顺序：disable → detach → 一次重启 →
确认系统原 adbd 的新身份、UID 2000、本次库不在 maps → remove。
原生组件自身不重启 adbd、不保存共享偏好、不启动网络、不重新挂载 USB。

probe 要求 init 与目标 adbd 使用相同挂载命名空间和 APEX 文件视图；未知布局拒绝。
0.3.38 修复 `/dev` 的 `nosuid` 继承问题：仅将已核验归属的 APEX bind 别名重新挂载为
只读、nodev、可执行且不带 nosuid，并回读核验；原 `/dev` 保留 nosuid，不修改
SELinux 强制模式或增加 nosuid_transition 允许规则。原 APEX 已设 nosuid/noexec 时拒绝覆盖。
管理器由调用方依据实际运行环境传入，不能只根据残留的管理器文件存在作判断。
只设置进程内 `service.adb.root=1` / `ro.debuggable=1`，不改全局属性、不禁用 RSA。
权限切换失败与共享开关状态必须分开报告；发生不明进程、外部 Root、挂载替换或
读取失败时保留记录，不删除外部挂载或重复切换。

本地构建：`powershell -NoProfile -ExecutionPolicy Bypass -File mobile/scripts/build-adb-root.ps1`。
默认输出 `mobile/build/adb-root-native-v3`；编译 ARM64 API 31，支持 16 KiB 页对齐。
版权与源码分发要求见 [NOTICE.md](NOTICE.md)。
