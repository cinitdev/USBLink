# 架构与目录职责

USBLink 包含 Windows 应用和 Android Root 模块，共用配对网络与连接协议。源码目录按运行端和构建职责分类，运行时标识与存储不跟随源码目录改名。

## Windows

`desktop/src/App.jsx` 负责界面与调用协调；连接页、网络设备、路径、计时、占用状态和 USB 状态模型位于相邻的具名文件。纯逻辑测试集中在 `desktop/tests/unit/`，浏览器和安装器检查位于 `desktop/tests/`。

`desktop/src-tauri/src/` 的主要职责：

| 领域 | 文件 |
| --- | --- |
| 应用入口和命令 | `main.rs` |
| 挂载、准备、断开与会话清理 | `attachment.rs`、`attachment_preflight.rs`、`detachment.rs`、`connections.rs`、`sharing_session.rs` |
| 加密网络、局域网发现与路径 | `mesh.rs`、`lan.rs`、`mesh_path.rs` |
| 应用在线、电脑身份、连接健康 | `presence.rs`、`computer_identity.rs`、`peer_health.rs`、`transport_state.rs` |
| USB 来源、型号与属性 | `usb_origin.rs`、`device_names.rs`、`device_metadata.rs` |
| Windows 权限、服务和文件操作 | `elevation.rs`、`services.rs`、`process.rs`、`atomic_file.rs` |

安装器和其许可证跟随 Tauri 工程，内置 EasyTier 保持原始字节。根 `scripts/build-windows.ps1` 负责最终安装包的交付检查。

## Android

```text
WebUI → 本机 Root 控制接口 → Controller
                              ├─ 网络、在线验证、访问名单、时限
                              ├─ 调试与 Root 状态／受控切换
                              ├─ SQLite 命令历史和连接事件
                              └─ SharingTransport
                                   ├─ USB 构建：UsbTransport → UsbIpServer → 系统 adbd
                                   └─ TCP 构建：旧 TcpAdb 开发传输
```

Java 包名保留 `io.usblink.mobile`，按 source set 组织目录，避免为文件分类同时改变协议和类身份。共用业务在 `mobile/daemon/src/`，两个传输各有自己的 `TransportFactory`；每次构建只选择一个，不再编译前筛掉另一份同名源码。

| 目录 | 作用 |
| --- | --- |
| `mobile/daemon/` | 平台与控制服务、组网、认证、Root、历史、事件和观察逻辑 |
| `mobile/transport/usb/` | USB ADB 模块适配、占用归属、USB/IP 协议、相关测试 |
| `mobile/transport/tcp/` | 开发版传输工厂和独立元数据 |
| `mobile/module/` | Magisk／APatch／KernelSU 共用安装、启动、监督、停止与卸载脚本 |
| `mobile/native/` | Root 动态库、包装器、桥接程序、原生测试和许可 |
| `mobile/webui/` | 四页 React 界面和宿主桥接 |
| `mobile/scripts/` | Java／DEX／原生／WebUI 的构建与打包组合 |
| `mobile/tools/` | 独立开发工具，不由正式模块启动 |

`mobile/module/module.prop` 是正式 USB 包的元数据；TCP 开发构建显式覆盖为 `mobile/transport/tcp/module.prop`。两种包保持同一个模块 ID，不并行安装。试验工具复用 USB 协议实现，不复制第三套源码。

## 源码、构建产物与运行数据

源码迁移不改变 Android 的 `/data/adb/modules/usblink-mobile/`、`/data/adb/usblink/`、控制协议、数据库布局或配对密钥。`config/history/runtime/logs` 是手机的运行数据分组，与仓库目录不是同一件事。

Windows 的应用标识、DPAPI 配置、安装目录规则和服务标识也不随 `desktop/` 目录变化。已安装程序不能直接使用新源码；本地构建、发布、安装和实际运行分别核验。

依赖只在根 npm 管理；Rust 保持独立 Cargo 锁文件。第三方源文件、许可证与二进制保留原始归属，不参与代码格式化或字节改写。缓存与截图放忽略目录，正式包集中到 `release/`。

## 旧路径对照

| 原位置 | 当前位置 |
| --- | --- |
| 根 `src/`、`src-tauri/`、`index.html`、Vite 配置 | `desktop/` 下对应位置 |
| `src/*.test.mjs` | `desktop/tests/unit/` |
| 根 `tests/` | `desktop/tests/` |
| `mobile/ksu/` | `mobile/module/`；原 TCP 元数据独立到 `transport/tcp/` |
| `mobile/experimental/usbip/src`、`module`、`test`、`module-test` | `mobile/transport/usb/src` 和 `test` |
| `mobile/experimental/usbip` 的真机启动工具 | `mobile/tools/usbip-probe/` |
| `mobile/experimental/usbip/MODULE.md` | 合并到 `mobile/README.md`，构建直接使用它 |
| `mobile/docs/` | `docs/mobile/` |
| 根 `docs/` 的桌面和发布记录 | `docs/desktop/`、`docs/releases/` |
| 根旧修复报告和发行草稿 | `docs/archive/`、`docs/releases/` |
| 根截图、`test-results/`、`backups/` | `artifacts/design/`、`artifacts/test-results/`、`artifacts/backups/` |

历史文档中的版本、真机结论和固定 GitHub tag 链接仍代表当时事实；新代码位置以本表和现有链接为准。
