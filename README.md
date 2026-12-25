# USBLink

中文 USB 共享工具：Windows 电脑可以共享本机 USB、连接远程 USB；安装手机模块后，也可以通过网络使用手机的 ADB 调试接口。设备使用同一个配对码加入 EasyTier 加密网络，无需注册账号。

[下载安装包](https://github.com/cinitdev/USBLink/releases/latest) · [手机模块](mobile/README.md) · [开发构建](docs/development.md) · [文档导航](docs/README.md) · [更新日志](CHANGELOG.md)

## 两种使用场景

| 场景 | 共享端 | 接收端 | 能做什么 |
| --- | --- | --- | --- |
| 电脑共享 USB | Windows USBLink + usbipd-win | Windows USBLink + usbip-win2 | 共享物理 USB，由接收电脑的对应驱动使用 |
| 手机共享自身调试接口 | USBLink Mobile Root 模块 | Windows USBLink + usbip-win2 | 使用电脑已有的 ADB / Android Studio 调试、安装应用和传输文件 |

手机模块提供 **Android ADB Interface**，不提供 MTP 便携存储、Fastboot、外接 U 盘或外接手机共享。它不是完整的手机 USB 数据线替代品。Windows USB/IP 对具体外设的兼容性仍取决于设备协议和驱动。

## 安装与连接

1. 从 Releases 下载 `USBLink-<版本>-x64-Setup.exe`，按中文向导安装。在程序设置页检查并安装所需 USB 组件；接收驱动要求 **usbip-win2 0.9.8.0 或更新版本**。
2. 在任意一台设备创建 USBLink 网络，其余手机、电脑使用**同一个配对码**加入。切换查看设备不用退出网络，也不用为每部手机重建网络。
3. 共享电脑在“设备”页选择本机 USB；共享手机按[模块说明](mobile/README.md)开启普通 USB 调试和“共享这台手机”。
4. 接收电脑进入“连接”，选择来源设备并点击连接。手机首次调试时，在手机确认 Android 的 RSA 授权。
5. 在“已连接”中可以单独断开一个设备。断线后需再次手动连接，程序不会自动重新挂载。

如果 Windows 已分配端口，设备却没有出现在设备管理器或 ADB 中，请先查看“连接 → 已连接”。遇到虚拟 USB 枚举失败或错误 43 时，按页面提示断开其他远程 USB，再选择“修复虚拟控制器”。确认后会断开故障挂载并重启 USB/IP 虚拟控制器。修复完成后，请手动连接设备。

电脑可以同时连接多部手机或多个来源的 USB，软件不设置网络成员或设备数量上限。**每部手机的 USB ADB 接口同时只允许一台电脑占用**；新版两端会显示占用电脑，其他电脑需等其释放。

### 局域网与互联网

手机提供两种共享方式，切换时保留配对码：

- **自动**：优先局域网，可通过互联网直连或中继连接异地电脑。
- **仅局域网**：不使用公网节点，同一 Wi-Fi／热点内可离线连接；仍需配对和访问验证。

连接页按实际观测显示局域网直连、互联网直连、中继或待确认。同一个路由器不保证广播和设备互通；访客网络、AP 隔离、防火墙会影响发现。网络连通与手机调试接口准备是不同状态，设备完成准备后才能挂载。

### 升级与共享状态

Windows 安装器默认直接更新，保留配对、设置、安装目录、快捷方式和已启用的开机启动。程序仍在运行时，由用户确认后结束进程并继续；强制退出留下的 USB 状态在下一次启动时清理。

Windows 的物理 USB 共享只在本次运行期间有效，正常退出先停止共享并清理接收的挂载。手机的共享开关会保存，重启按保存状态恢复；关闭共享会结束会话、断开网络并保留配对码，重新开启无需重启手机。

## 手机模块功能

- Android 12+、ARM64、Root；同一个 ZIP 支持 Magisk、APatch、KernelSU 的模块安装入口。Magisk 使用另外安装并授权的 KsuWebUI。
- 设备／连接／历史／设置四页 WebUI，蓝白与藏蓝配色，状态静默刷新。
- 电脑访问批准、备注、禁止；限时共享到期关闭会话和网络。不限时隐藏共享计时。
- SQLite 保留最近 **200 条**可观察的 ADB 命令，默认每页 **50 条**；相邻相同命令仅保留首条及其返回。
- 可选 adbd Root、USB 调试检测、独立连接事件与按需脱敏诊断。

Root 适配取决于具体 ROM 和管理器，不代表所有组合均已验证。启停共享或切换 adbd Root 可能中断调试；电脑继续使用原有 ADB，USBLink 不启动另一套桌面 ADB 服务。完整说明见[手机模块 README](mobile/README.md)。

## 源码目录

```text
USBLink/
├─ desktop/                 Windows 前端、Tauri 后端、安装器与测试
│  ├─ src/                  React 界面与状态模型
│  ├─ src-tauri/            Rust、Windows 集成、NSIS、内置 EasyTier
│  └─ tests/                单元测试及显式运行的 UI／安装器检查
├─ mobile/                  Android 模块
│  ├─ daemon/               app_process 守护进程与测试
│  ├─ transport/            USB ADB 正式实现、TCP 开发实现
│  ├─ module/               三种 Root 管理器共用的安装模板
│  ├─ webui/                手机界面
│  ├─ native/               adbd Root 原生适配及许可证
│  ├─ scripts/              编译、依赖校验、打包
│  ├─ tools/                需明确授权的独立真机试验工具
│  └─ vendor/               Android EasyTier 清单与许可
├─ scripts/                 仓库级构建交付入口
├─ docs/                    文档导航、开发指南与架构说明
├─ release/                 本地安装包、模块 ZIP、校验文件（不入库）
└─ artifacts/               本地截图、检查输出、备份（不入库）
```

根目录统一维护 npm 依赖。Java 包名、Rust 模块和运行时协议不因目录整理而变更；手机的数据目录仍是 `/data/adb/usblink/`。

## 开发入口

所有命令均在仓库根目录运行；环境要求、产物路径和测试边界见[开发指南](docs/development.md)。

```powershell
npm ci
npm run dev                # 桌面浏览器预览
npm run tauri:dev          # Windows 原生开发运行
npm run tauri:build        # 中文 Windows 安装包 + SHA-256 / 权限检查
npm run mobile:dev         # 手机 WebUI 预览
npm run mobile:build       # USB ADB 模块：检查、编译、打包
```

当前正式版本为 [Windows **0.3.29** 和 Mobile USB **0.3.51**](https://github.com/cinitdev/USBLink/releases/tag/v0.3.29)。Windows 增加虚拟 USB 枚举检查和控制器修复。手机模块支持刷入时热更新，并可在断电后清理已失效的网络记录。首次安装手机模块仍需重启。

## 文档与第三方组件

- [文档导航](docs/README.md)：使用、开发和架构说明的入口。
- [架构与目录职责](docs/architecture.md)：源码位置、构建组成与运行数据。
- [Windows 开发说明](desktop/README.md)及[安装器维护](desktop/src-tauri/INSTALLER.md)。
- [第三方声明](THIRD_PARTY_NOTICES.md)：EasyTier、Tauri 安装器模板等来源与许可；adbd Root 原生部分另有[许可说明](mobile/native/adb-root/NOTICE.md)。保留上游二进制、哈希和许可文件。

具体兼容范围以对应设备、ROM 和网络环境的实测为准。
