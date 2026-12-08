# Mobile 0.3.37 · adbd Root 集成与验证

日期：2026-11-21。本地构建；未发布 GitHub、未安装到用户手机。

## 实现

- 首页新增独立的 adbd Root 控件，默认关闭，仅当前开机有效。停止模块会尝试撤销本模块提供的 Root；重启后不会自动开启。原有共享开关仍持久化，Root 操作不写共享偏好或配对。
- 当前 KernelSU 使用 `ksud feature check/get/set adb_root`，确认原生库存在后仅切换这一内核功能，再重启一次 adbd；不调用 `feature save`、不读取管理器保存的功能配置、不自行安装 ksud 或提取库。
- APatch／Magisk 以及有明确“不支持原生功能”结果的 KSU 使用独立 ARM64 动态 APEX 适配。只有 init 与 adbd 挂载视图一致、原系统进程身份和普通权限均可核验才允许准备。复制原 adbd 与同 APEX 库到私有临时目录，使用可撤销挂载与仅限该进程的属性 hook，保留 ADB RSA 和 SELinux Enforcing。
- 开启、关闭和共享自身导致的 adbd 重启均核验进程启动时间、UID、可执行文件与注入来源。外部已运行的 Root 只显示“adbd 已有 Root 权限”，不接管。KSU 的全局功能状态不能单独证明归属；独立适配使用随机 token 对应库与挂载。
- 关闭独立适配时先禁用并撤销本模块挂载，再重启原系统 adbd，确认新的 UID 2000、注入已退出后清理临时副本。失败保留恢复记录与关闭入口，不重复开启、不自动 USB 挂载。
- Root 状态读为只读；仅首页可见时主动查询，常规状态快照不反复运行原生工具。修改必须经过本地 Root 控制 socket 与串行控制器，WebUI 明确提示调试中断并再次确认。

## 数据和包

- `runtime/adbd-root-owner-v3.json`：新格式、当前开机的所有权与操作记录。旧 Root 偏好与日志仍不读取。
- `/dev/usblink-adbd-v3/<token>/`：独立适配的原文件副本、配置与挂载标识，重启自然清空。
- 模块 `0.3.37`，TCP 开发构建 `0.2.22`；Windows 保持 `0.3.21`。原生组件连同 GPL 许可、上游出处、全部源码和构建脚本分发。

## 已完成

- K70：只读确认 Android 15、KernelSU 3.3.1（uapi 5）、原生 adb_root 支持且关闭、库存在，adbd UID 2000。K40：只读确认 Android 12、APatch 11282、adbd UID 2000。两机 init/adbd 挂载命名空间与 APEX 文件 inode 一致；K40 残留 Magisk 文件没有用于推断当前管理器。
- 57 项 Java 所有权与生命周期检查、8 项控制器 Root／共享隔离检查、173 项原 TCP 安全检查以及 USB 调试启用门槛检查通过。
- 29 项前端 API／Root／请求序列检查通过；真实 React 浏览器检查通过：确认一次、取消、外部 Root、失败恢复、页面隐藏失效与旧响应隔离。
- ARM64 NDK 原生组件、Java／DEX 和 WebUI 已编译。原生库按 16 KiB 页对齐。

## 尚未证明

尚未在 K70／K40 切换实际 adbd 权限，没有 Magisk 真机。构建与模拟检查不代表 ROM 注入、动态转换、远程 shell 的 UID／SELinux 权限、push/pull 和安装应用均已验收。

可选的 `AdbdRootCycleMain` 不进入生产 JAR；仅供得到明确授权后在 K70 做一次本机运行的 KSU 开启／关闭检查。当前仅有 USBLink 远程连接，重启 adbd 会中断电脑通道；检查进程会尝试在手机本地恢复并保存输出，但电脑仍需用户手动连接。不能把准备好检查程序当作已执行或已通过。
