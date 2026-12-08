# 源码与文档分类记录 · 2026-12-08

本轮只调整源码位置、构建与测试路径、文档和本地产物归类，没有更改 USB／网络／Root 业务规则，没有发布、安装或刷入。Windows 保持 0.3.27，USB 模块保持 0.3.46，TCP 开发构建保持 0.2.31。

## 保存与分类

迁移前记录了 288 个受版本控制或待提交源码／文档的路径、长度与 SHA-256；移动完成、尚未编辑路径时，288 个文件哈希全部相同。此前已有的局域网、占用提示、WebUI 等未提交修改保留。

- Windows 整体移入 `desktop/`，单元测试与界面源码分开。
- 正式 USB 代码从旧 experimental 目录移出，与 TCP 构建按 source set 分开；Java 包名和运行协议不改。
- 通用管理器模板为 `mobile/module/`；试验脚本为 `mobile/tools/usbip-probe/`，共用生产协议源码。
- 当前指南与历史记录分开；模块随包 README 直接使用 `mobile/README.md`。
- 本地旧 README 备份在 `artifacts/reorganization-2026-12-08/`；截图、已有备份和检查输出均保留在忽略目录，没有清理用户设备数据。

完整目录及原位置对照见[架构说明](architecture.md)。

## 已执行检查

| 检查 | 结果与范围 |
| --- | --- |
| `npm test` | 34 项桌面状态模型测试通过，使用迁移后的 imports |
| `npm run mobile:webui:test` | 53 项 WebUI／桥接检查通过 |
| 管理器安装脚本夹具 | 22 个安装场景、6 个 BusyBox 发现场景通过 |
| 数据目录／生命周期脚本 | 48 项整理检查、73 项生命周期检查通过 |
| Java source sets | 共用业务与 USB、TCP 工厂分别编译通过；USB 主机测试源码全部编译通过 |
| `npm run tauri:build` | Windows x64 安装包构建成功；迁移旧 Tauri 缓存内的绝对路径失效，重建该缓存后通过 |
| `npm run installer:check` | 构建产物与交付 EXE 显式 Medium 标签、SHA-256 一致 |
| Rust 测试目标编译 | `cargo test --manifest-path desktop/src-tauri/Cargo.toml --locked --bin USBLink --no-run` 通过；未执行真实设备测试 |
| USB／TCP ZIP | 使用 `-SkipTests` 完成两种构建；USB ZIP 元数据、README、DEX、WebUI、许可与 SHA-256 核对通过，不含回归测试页面 |
| PowerShell／文档 | 构建和检查脚本语法通过；本地 Markdown 链接检查通过 |
| 桌面浏览器预览 | 新 Vite 入口运行，设备页及多来源连接页正常加载，仅示例数据 |

## 两项原有回环检查未通过

没有修改预期或重跑来掩盖失败，相关测试与生产 Java 文件相对本轮迁移前均保持字节一致：

1. `mobile/transport/usb/test/io/usblink/mobile/usbip/ProtocolTest.java` 的 `listenerRebind`：关闭服务后读取等待连接，Windows 返回 `Connection reset`，测试只接受 EOF（`-1`）。需要另行确认关闭竞态及跨平台断开语义。
2. `mobile/transport/usb/test/io/usblink/mobile/UsbModuleTest.java` 的 `diagnostics`：测试预期诊断仅含 `at/code/message/intentional/bytes`，实际还包含 `peer`，字段集合断言失败。需要结合当前诊断契约另行处理。

所以本轮不是全量测试通过，默认带测试的模块构建仍可能被这些检查阻断；本轮 ZIP 为明确跳过测试的构建，不能当作真机稳定性验收。没有安装到当前 Windows，也没有操作 K40／K70 或自动连接 USB。
