# 架构与目录职责

USBLink 包含 Windows 应用和 Android Root 模块，共用配对网络与连接协议。源码目录按运行端和构建职责分类，运行时标识与存储不跟随源码目录改名。

## Windows

`desktop/src/App.jsx` 负责界面与调用协调；连接页、网络设备、路径、计时、占用状态和 USB 状态模型位于相邻的具名文件。纯逻辑测试集中在 `desktop/tests/unit/`，浏览器和安装器检查位于 `desktop/tests/`。

`desktop/native/src/` 的 C++20 代码按职责组织。

| 领域 | 文件 |
| --- | --- |
| 应用入口、窗口和命令分发 | `main.cpp`、`window.cpp`、`commands.cpp` |
| 挂载、准备、断开与会话清理 | `usb.cpp`、`usb_flow.cpp`、`usb_records.cpp` |
| 网络进程、配对、局域网发现与路径 | `network.cpp`、仓库根目录 `network/` |
| 应用在线、电脑身份、连接健康 | `network_crypto.cpp`、`network_metadata.cpp`、`network_wire.cpp` |
| USB 来源、型号和虚拟端口 | `devices.cpp`、`devices_names.cpp`、`devices_ports.cpp` |
| Windows 权限、服务、进程和文件操作 | `maintenance.cpp`、`core.cpp` |

WebView2 从可执行文件载入本地资源。`desktop/src/native.mjs` 按请求编号匹配异步结果，原生端只接收本地页面的白名单操作。安装器位于 `desktop/installer/`，根 `scripts/build-windows.ps1` 负责最终安装包的交付检查。

## 内置网络

`shared/NetworkEngine.jsx` 选择 VNT 或 EasyTier。Windows 将选择保存在本机网络目录的 `engine` 文件里，Android 复用 `config/network-mode.json`。没有设置时默认 VNT。配对数据仍按原协议编码，配对码中的历史 relay 字段不决定使用哪个核心。

`network/easytier/` 统一维护 Windows 和 Android 两份依赖清单、下载脚本及许可。`network/vnt/` 维护 VNT 适配程序和构建脚本。两端从各自的 `network/build/<平台>/` 取用产物。

VNT 模式下，`network/vnt.go` 启动 `usblink-vnt`，通过匿名管道提供从配对信息独立派生的组网编号、传输密码及本次进程的随机凭据。VNT 只传输 USBLink 使用的 QUIC 数据流，不启用系统网卡、网段出口或任意端口映射。流交付到回环地址时校验进程凭据和请求编号，USBLink 继续执行双向 TLS 和原有的访问审批。服务器列出某个节点不能证明应用在线。

公共服务使用自签名证书，`network/vnt/main.rs` 固定了接入时观察到的指纹。证书轮换须重新核验并发布更新，不自动关闭校验。VNT 节点间的加密密钥和真实配对码不提供给组网服务器。

EasyTier 模式由 `network/easytier.go` 启动两端内置的原版核心。无网卡模式仅允许 USBLink 动态监听端口。本地控制和用户态代理只监听 IPv4 回环，手机另有限制 Root 访问的 OUTPUT 规则。配对密钥以不同用途派生组网编号和加密凭据。对端列表只用于发现，设备还必须通过原有的双向 TLS、在线校验和访问审批。进程退出、共享关闭或切换核心时撤销旧会话，不启动全局系统服务。

`network/` 构建两端共用的独立进程。它通过父进程的匿名管道接收网络配置并回报实时状态，父进程退出后随之结束。手机选择仅局域网时不会启动任何互联网组网核心。局域网发现使用经过认证的 UDP 43242 广播，连接使用 TCP 43243 双向 TLS。Windows 局域网防火墙规则仅面向网络程序和本地子网。

USB/IP 驱动在本机通过专属回环地址的 43240 端口访问已配对设备，控制协议使用回环 3241。地址只用于转发，不能代替双向 TLS、应用在线校验、电脑签名或手机的访问授权。手机关闭共享时停止网络子进程。链路变化不会重新提交挂载。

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
| `mobile/module/` | 共用安装、启动、监督、停止与卸载脚本。子目录 `META-INF/` 提供 Magisk 的 Recovery 入口 |
| `mobile/native/` | Root 动态库、包装器、桥接程序、原生测试和许可 |
| `mobile/webui/` | 四页 React 界面和宿主桥接 |
| `mobile/scripts/` | Java／DEX／原生／WebUI 的构建与打包组合 |
| `mobile/tests/` | 安装入口、管理器兼容、热更新事务和进程生命周期测试 |

`mobile/module/module.prop` 是正式 USB 包的元数据。TCP 开发构建显式覆盖为 `mobile/transport/tcp/module.prop`。两种包保持同一个模块 ID，不并行安装。

## 源码、构建产物与运行数据

源码迁移不改变 Android 的 `/data/adb/modules/usblink-mobile/`、`/data/adb/usblink/`、控制协议、数据库布局或配对密钥。`config/history/runtime/logs` 是手机的运行数据分组，与仓库目录不是同一件事。

Windows 的应用标识、DPAPI 配置、安装目录规则和服务标识也不随 `desktop/` 目录变化。已安装程序不能直接使用新源码；本地构建、发布、安装和实际运行分别核验。

前端依赖在根 npm 管理，Windows 原生依赖由 `scripts/native-deps.ps1` 固定版本并校验。VNT 使用上游 Cargo 锁文件。第三方源文件、许可证与二进制保留原始归属。缓存与截图放忽略目录，正式包集中到 `release/`。

当前指南保留在 `docs/`，版本变化记录于 `CHANGELOG.md`。排查记录、单次验证报告、发布草稿和截图仅保留在本地 `artifacts/`，不随源码发布。
