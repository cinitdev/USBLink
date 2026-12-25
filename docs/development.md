# 开发、构建与检查

所有示例命令从仓库根目录执行。仓库使用一个 npm 依赖树，Windows 与 Android 构建分别输出，开发缓存不提交。

## 环境

| 目标 | 工具 |
| --- | --- |
| 两端界面 | Node.js 20.19+ 或 22.12+，npm |
| Windows 安装包 | Windows x64、Rust stable MSVC、Visual Studio C++ Build Tools、Windows SDK；运行时需要 WebView2 |
| Android 模块 | JDK 17+，Android SDK Platform 35、Build Tools 35.0.0、带 Windows LLVM 工具链的 Android NDK |
| 模块脚本检查 | Windows 上的 Git Bash；默认路径为 `C:/Program Files/Git/bin/bash.exe`，可用 `USBLINK_TEST_BASH` 指定 |

`javac` / `java` / `jar` 需在 PATH。模块构建读取 `ANDROID_HOME`，未设置时使用 `%LOCALAPPDATA%/Android/Sdk`，也支持 `-AndroidSdk` 参数。Java 编译目标为 11，DEX 最低 API 为 31；SDK 编译版本不等于最低运行版本。

```powershell
npm ci
powershell -NoProfile -ExecutionPolicy Bypass -File mobile/scripts/fetch-easytier.ps1
```

Windows EasyTier 已作为未修改资源保存在仓库。Android 下载脚本核对固定清单和 SHA-256；首次模块主机测试还会下载校验过的 SQLite JDBC 依赖到 `mobile/build/test-libs/`。

## Windows

```powershell
npm run dev
npm test
npm run build
npm run tauri:dev
npm run tauri:build
```

- `dev`：浏览器预览，默认端口 5173；不启动真实 USB 业务。
- `tauri:dev`：原生开发窗口，使用真实后端，可能操作 USB／网络，按具体测试任务使用。
- `tauri:build`：构建中文 NSIS 安装包，校验产品版本、生成时间、显式 Medium 完整性标签和 SHA-256，复制到 `release/`，不会启动安装程序。
- 原始产物：`desktop/src-tauri/target/release/bundle/nsis/USBLink_<版本>_x64-setup.exe`。
- 交付产物：`release/USBLink-<版本>-x64-Setup.exe` 及 `.sha256`。

直接运行 Tauri 后可用 `npm run installer:package` 完成交付；`npm run installer:check` 只读复查，是交付／发布前的必需检查。脚本拒绝自定义 Cargo 输出目录和构建目标，避免取错安装包。详见[安装器维护](../desktop/src-tauri/INSTALLER.md)。

按改动需要运行 Rust 测试：

```powershell
cargo test --manifest-path desktop/src-tauri/Cargo.toml --locked
```

标记 ignored 的跨端协议和真实二进制测试需要各自前置环境，不能为凑检查数量启用。浏览器回归位于 `desktop/tests/ui-*.mjs`，依赖额外 Playwright 测试环境；默认 `npm test` 只跑纯逻辑单元测试。安装器流程测试会使用专用产品或要求无现有安装的账户，应先阅读脚本与维护文档。

## Android USB ADB 模块

```powershell
npm run mobile:dev
npm run mobile:webui:test
npm run mobile:build
```

预览地址：`http://127.0.0.1:5174/?preview=1&usb=1&history=1&health=1`。预览使用内存示例，普通浏览器没有 Root 桥接时不模拟模块成功。

`mobile:build` 调用 `mobile/scripts/build.ps1 -UsbAdb`，执行脚本、Java、WebUI 检查，编译 DEX 与原生 Root 适配，构建 WebUI，复制共用安装模板和经过哈希校验的 EasyTier，输出 ZIP 与 SHA-256。构建使用：

1. `mobile/daemon/src/` 的共用业务。
2. `mobile/transport/usb/src/` 的正式传输与唯一 USB TransportFactory。
3. `mobile/module/` 的生命周期脚本与正式 `module.prop`。
4. `mobile/webui/dist/`、`mobile/native/adb-root/` 和相关许可。

输出为 `release/USBLink-Mobile-<版本>-arm64.zip`，中间文件在 `mobile/build/usb-module/`。当前模块用户说明直接复制自 `mobile/README.md`，不维护第二份随包说明。

已有相关检查通过、仅重打包时可显式使用：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File mobile/scripts/build.ps1 -UsbAdb -SkipTests
```

`-SkipTests` 不等于验证通过。模块包检查应核对 `module.prop`、`lib/usblink-daemon.jar`、`webroot/`、原生适配与许可，确认不夹带测试页面；构建／ZIP／手机已激活版本分别确认。

模块构建生成 `build.prop` 和 `payload.sha256`，分别标识实际构建和运行文件。管理器移除的 `customize.sh` 和 `README.md` 不进入运行文件清单。首次安装按管理器流程暂存，重启后加载。已有正式程序的在线更新在安装 shell 收尾后执行文件校验、`renameat2(RENAME_EXCHANGE)` 和新后台构建 ID 核验。配对、历史与共享偏好保存在模块目录之外。

原生辅助程序的 `start-service` 只启动固定路径的监督脚本。它创建独立会话、关闭管理器继承的文件描述符、进入 init 的挂载命名空间并使用 `/` 作为工作目录。父进程核验 exec 结果，action 再确认实际状态响应。开机启动与管理器操作共用这一入口，热更新收尾同时验证监督进程身份和后台构建。

KernelSU 的部分版本会在 shell 退出后读取暂存的 `module.prop` 并创建正式目录的 `update`。固定路径的原生助手在 shell 返回前登记一次文件事件通知。收尾过程核对构建 ID 和本次安装记录，只移除匹配的暂存包与本模块标记。中断恢复通过再次刷入同包进入，管理器“操作”仅用于恢复后台。

相关回归入口为 `node mobile/tests/hot-update.mjs`、`node mobile/tests/action-lifecycle.mjs` 和 `ModuleBuildTestMain`。热更新回归在 Linux 上增加真实 action／supervise／status 进程链及安装会话退出后的存活检查，以模拟后台替代 Android JVM。`mobile/native/tests/module-swap.sh` 测试原子交换。这两项 Linux 原生检查要求 Root，使用隔离临时目录。测试与本地构建不代表已在手机管理器中验收。

### 开发与诊断工具

- `npm run mobile:build:tcp`：旧 TCP 开发构建，选择 `mobile/transport/tcp/`，不分发为 USB ADB 正式包。
- `mobile/tools/usbip-probe/`：早期独立 USB 试验工具，复用正式协议源码，不进入模块，不在常规构建中部署或运行。
- `mobile/daemon/android-test/`、`mobile/scripts/build-adbd-root-check.ps1`：需明确目标和授权的真机检查。

构建命令均不刷机、不切换手机权限、不运行 ADB 安装或 USB 挂载。手机在线仅授权只读诊断，安装／Root 切换／试验挂载需按用户的具体授权执行。

## 输出与文档约定

| 路径 | 内容 |
| --- | --- |
| `release/` | 可交付安装包、模块 ZIP、校验文件 |
| `desktop/dist/`、`desktop/src-tauri/target/`、`desktop/src-tauri/gen/` | Windows 编译缓存与生成文件 |
| `mobile/build/`、`mobile/webui/dist/` | Android 编译、测试和界面产物 |
| `artifacts/test-results/`、`artifacts/design/`、`artifacts/backups/` | 本地验证输出、截图和保留备份 |
| `artifacts/development-notes/` | 本地排查、验证过程和发布草稿，不提交 |
| `docs/` | 当前开发和架构指南 |

生成／本地目录均不入库；用户数据和已有备份不作为清理对象。公开指南说明当前行为，版本变化写 `CHANGELOG.md`，单次排查和检查过程仅保留在本地 `artifacts/`。更新版本时分别维护 Windows 的根 package/lock、Cargo/lock、Tauri 配置，以及手机 `mobile/module/module.prop`。

当前两项 USB 回环检查仍待修正：`ProtocolTest.listenerRebind` 在 Windows 关闭套接字后可能收到 `Connection reset` 而非 EOF；`UsbModuleTest.diagnostics` 的字段集合预期缺少实际返回的 `peer`。使用 `-SkipTests` 打包不代表这两项已通过。
