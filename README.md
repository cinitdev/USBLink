# USBLink

USBLink 支持 Windows 电脑之间共享 USB，也能把手机的 ADB 调试接口提供给电脑。两端使用同一个配对码，局域网可离线直连，异地默认走内置 VNT，无需登录账号。也可切换到免登录的 EasyTier。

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

**从 0.3.x 升级时，请同时更新参与连接的电脑和手机。** 已有配对码和电脑身份可以继续使用。Windows 安装器会自动检查并移除 USBLink 自己安装的旧版 EasyTier 服务，必要时 Windows 会请求管理员授权。如果上次退出后还有 USB 连接，程序会在启动清理完成后继续处理。局域网发现的防火墙权限可在“连接 → 管理网络”中配置。

两端在 **设置 → 互联网组网核心** 中选择相同的核心，默认 VNT。手机切换前先关闭共享，电脑切换前断开已挂载的 USB 并停止本机 USB 共享。切换保留现有配对码，不会自动挂载。新版 EasyTier 需要两端均为 0.4.3 或更高版本，不能与旧版 0.3.x 的系统服务直接互通。

[VNT 公共服务](https://rustvnt.com/docs/quick-start/)面向体验。直连不可用时可通过公共中继通信，速度可能受限。两端使用 USBLink 双向认证，不会启用 VNT 的通用端口映射。

选择 EasyTier 后，程序使用原版 2.6.4 核心和社区中继，不安装系统服务或创建虚拟网卡。两种方式均免登录，只运行当前选中的核心。

- **自动**优先使用局域网，异地使用所选的组网核心直连或中继。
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
├─ desktop/                 Windows 客户端、安装器与测试
│  ├─ src/                  React 界面与状态模型
│  ├─ native/               C++20、Win32、WebView2、USB 与网络控制
│  ├─ installer/            NSIS 安装、升级和卸载
│  └─ tests/                单元测试及显式运行的 UI／安装器检查
├─ mobile/                  Android 模块
│  ├─ daemon/               app_process 守护进程与测试
│  ├─ transport/            USB ADB 正式实现、TCP 开发实现
│  ├─ module/               共用安装模板、Magisk Recovery 入口与生命周期脚本
│  ├─ webui/                手机界面
│  ├─ native/               adbd Root 原生适配及许可证
│  ├─ scripts/              编译、依赖校验、打包
│  └─ tests/                安装、热更新和后台生命周期测试
├─ network/                 两端共用的网络桥和离线直连
│  ├─ easytier/             两个平台的下载清单、校验脚本与许可
│  └─ vnt/                  VNT 适配与构建脚本
├─ shared/                  两端共用的组网核心选择界面
├─ scripts/                 仓库级构建交付入口
└─ docs/                    文档导航、开发指南与架构说明
```

根目录统一维护 npm 依赖。桌面主程序和安装辅助程序使用 C++20。首次构建会下载并校验固定版本的网络依赖，成品内置所需程序。下载缓存、安装包、设备排查记录和本地工具不随源码发布。手机的数据目录仍是 `/data/adb/usblink/`。

## 从源码构建

在 Windows 上按[开发指南](docs/development.md)装好目标平台的编译工具后，进入仓库根目录，按需选择一条命令。首次构建需要联网，会自动安装前端依赖、下载并校验所需组件，无需从旧版安装包复制文件。

```powershell
npm run desktop:build      # 只构建 Windows 安装程序
npm run mobile:build       # 只构建 Android 模块
npm run build:all          # 依次构建两端
```

成品在 `release/` 下，包括 `USBLink-<版本>-x64-Setup.exe`、`USBLink-Mobile-<版本>-arm64.zip` 和同名的 SHA-256 校验文件。

### 开发与测试

```powershell
npm ci                     # 单独准备依赖，或在依赖清单更新后重新安装
npm run dev                # 桌面浏览器预览
npm run desktop:test       # 原生隔离测试和 WebView2 加载检查
npm run desktop:dev        # Windows 原生开发运行
npm run mobile:dev         # 手机 WebUI 预览
```

当前正式版提供 [Windows **0.4.8** 安装程序](https://github.com/cinitdev/USBLink/releases/download/v0.4.8/USBLink-0.4.8-x64-Setup.exe) 和 [Android **0.4.8** 模块](https://github.com/cinitdev/USBLink/releases/download/v0.4.8/USBLink-Mobile-0.4.8-arm64.zip)。[发布页](https://github.com/cinitdev/USBLink/releases/tag/v0.4.8)提供完整更新日志与 SHA-256 校验文件。

## 文档与第三方组件

- [文档导航](docs/README.md)：使用、开发和架构说明的入口。
- [架构与目录职责](docs/architecture.md)：源码位置、构建组成与运行数据。
- [Windows 开发说明](desktop/README.md)及[安装器维护](desktop/installer/INSTALLER.md)。
- [第三方声明](THIRD_PARTY_NOTICES.md)：VNT、EasyTier、Tauri 安装器模板等来源与许可；adbd Root 原生部分另有[许可说明](mobile/native/adb-root/NOTICE.md)。保留上游二进制、哈希和许可文件。

具体兼容范围以对应设备、ROM 和网络环境的实测为准。
