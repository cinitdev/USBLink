# 开发、构建与检查

所有示例命令从仓库根目录执行。首次拉取源码后，在安装好工具链的 Windows 电脑上运行 `npm run desktop:build` 或 `npm run mobile:build` 即可。运行 `npm run build:all` 会依次构建两端并把成品放入 `release/`。前一个构建失败时会停止。

两个构建共用根目录的 `package-lock.json`。没有 `node_modules/` 时，构建入口自动运行 `npm ci`。已有的开发依赖会保留，切换了锁文件或安装不完整时可手动执行 `npm ci`。初次构建需要能访问 npm、GitHub 及所选平台使用的依赖源，不需要提前准备项目的下载缓存。

## 环境

| 目标 | 工具 |
| --- | --- |
| 两端共用 | Node.js 20.19+ 或 22.12+、npm、Git、curl、Go 和支持 Rust 2024 edition 的工具链 |
| Windows 安装包 | Windows x64、Visual Studio 桌面 C++ 工作负载、CMake ≥ 3.24、Ninja、Windows SDK、NSIS 3、WebView2 运行时 |
| Android 模块 | JDK 17+、Android SDK Platform 35、Build Tools 35.0.0、带 Windows LLVM 工具链的 Android NDK、Rust 的 `aarch64-linux-android` 目标 |
| 模块脚本检查 | Windows 上的 Git Bash；默认路径为 `C:/Program Files/Git/bin/bash.exe`，可用 `USBLINK_TEST_BASH` 指定 |

`javac` / `java` / `jar` 需在 PATH。模块构建读取 `ANDROID_HOME`，未设置时使用 `%LOCALAPPDATA%/Android/Sdk`，也支持 `-AndroidSdk` 参数。Java 编译目标为 11，DEX 最低 API 为 31；SDK 编译版本不等于最低运行版本。

```powershell
npm ci
go -C network test ./...
```

Windows 客户端和安装辅助程序使用 C++20。`scripts/native-deps.ps1` 自动下载并校验 WebView2 SDK、nlohmann/json、OpenSSL 和首次编译静态库所需的便携 Perl。原生依赖下载中断后，重新执行同一构建命令即可使用 `desktop/native/build/deps/` 中的部分文件续传。构建脚本按固定摘要验证完整文件后才解包。`npm run desktop:test` 可单独构建和验证原生层。

完整安装包和 Android 模块均包含独立的 VNT 组网组件。只有构建 VNT 才需要 Rust 2024 edition 工具链。Android 目标用 `rustup target add aarch64-linux-android` 安装。需要 Git 和 curl。VNT 2.0.13 的源码归档通过 SHA-256 校验，依赖由上游 Cargo.lock 固定。

安装支持工具链自动选择的 Go。两端构建都会调用 `network/build.ps1`，选择 Go 1.27.5 和 `network/go.mod` 锁定的依赖。首次构建需要联网下载网络依赖和主机测试使用的 SQLite JDBC。

构建脚本根据 `network/easytier/windows.json` 或 `android.json` 下载 EasyTier 2.6.4 官方 ZIP，校验大小和 SHA-256，仅提取并校验核心程序和命令行工具。Windows 将网络组件嵌入 EXE，Android 将其放进模块的 `bin/` 目录。要离线提取 EasyTier，请将清单指定的原版 ZIP 放在 `network/build/downloads/`，再执行对应命令。

```powershell
./network/easytier/fetch.ps1 -Target windows -Offline
./network/easytier/fetch.ps1 -Target android -Offline
```

## Windows

```powershell
npm run dev
npm test
npm run build
npm run desktop:dev
npm run desktop:build
```

- `dev`：浏览器预览，默认端口 5173；不启动真实 USB 业务。
- `desktop:dev`：原生开发窗口，使用真实后端，可能操作 USB／网络，按具体测试任务使用。
- `desktop:build`：构建中文 NSIS 安装包，校验产品版本、生成时间、显式 Medium 完整性标签和 SHA-256，复制到 `release/`，不会启动安装程序。
- 原始产物：`desktop/native/build/release/bundle/nsis/USBLink_<版本>_x64-setup.exe`。
- 交付产物：`release/USBLink-<版本>-x64-Setup.exe` 及 `.sha256`。

通过 `scripts/build-native.ps1` 单独生成 NSIS 包后，可用 `npm run installer:package` 完成交付。发布前必须运行 `npm run installer:check`，详见[安装器维护](../desktop/installer/INSTALLER.md)。旧命令 `tauri:dev`、`tauri:build` 作为 npm 别名保留，实际调用 C++20 构建入口。

以下命令执行原生模拟测试和隔离的 WebView2 加载检查，跳过真实 USB 清理和公网组网。

```powershell
npm run desktop:test
```

可选的本机检查命令 `desktop/native/build/out/USBLinkTests.exe --inspect-windows` 读取已安装组件版本、驱动状态、挂载数量和旧服务归属。此操作不启动 USB 会话清理。

界面回归位于 `desktop/tests/ui-*.mjs`，依赖 Playwright 和 Edge。先运行 `npm run build`，再用 Node 运行各脚本。脚本从 `desktop/dist/` 加载页面，通过模拟的 WebView2 消息测试连接和断开操作。可通过 `PLAYWRIGHT_MODULE` 指定 Playwright 路径。默认 `npm test` 只跑前端单元测试。安装器流程测试需按[安装器维护](../desktop/installer/INSTALLER.md)使用独立测试产品或专用账户。

## Android USB ADB 模块

```powershell
npm run mobile:dev
npm run mobile:webui:test
npm run mobile:build
```

预览地址：`http://127.0.0.1:5174/?preview=1&usb=1&history=1&health=1`。预览使用内存示例，普通浏览器没有 Root 桥接时不模拟模块成功。

`mobile:build` 调用 `mobile/scripts/build.ps1 -UsbAdb`，执行脚本、Java、WebUI 检查，编译 DEX 与原生 Root 适配，构建 WebUI、VNT 和 EasyTier 网络程序，输出 ZIP 与 SHA-256。构建使用以下目录。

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

模块构建生成 `build.prop` 和 `payload.sha256`，分别标识实际构建和运行文件。ZIP 根目录下的 `META-INF/com/google/android/` 包含原版 Magisk `update-binary` 和仅含 `#MAGISK` 一行的 `updater-script`。这两个安装入口与 `customize.sh`、`README.md` 不进入运行文件清单。构建结束时自动核对 ZIP 路径、安装入口和清单摘要，可单独执行 `./mobile/scripts/verify-module.ps1 -ZipPath <模块包路径>`。更新官方安装脚本时须同时核对来源和验证脚本中的摘要。

首次安装按管理器流程暂存，重启后加载。已有正式程序的在线更新在安装 shell 收尾后执行文件校验、`renameat2(RENAME_EXCHANGE)` 和新后台构建 ID 核验。配对、历史与共享偏好保存在模块目录之外。

原生辅助程序的 `start-service` 只启动固定路径的监督脚本。它创建独立会话、关闭管理器继承的文件描述符、进入 init 的挂载命名空间并使用 `/` 作为工作目录。安装流程与 Action 核实监督进程、控制进程、父子关系、启动时间及进程继承的 `USBLINK_BUILD_ID`。进程启动确认不依赖 WebUI 快照或网络状态。停止流程用 `F_GETLK` 核实 Java 控制锁，持锁 PID 必须通过进程归属检查才可处理。

KernelSU 的部分版本会在 shell 退出后读取暂存的 `module.prop` 并创建正式目录的 `update`。固定路径的原生助手在 shell 返回前登记一次文件事件通知。收尾过程核对构建 ID 和本次安装记录，只移除匹配的暂存包与本模块标记。中断恢复通过再次刷入同包进入，管理器“操作”仅用于恢复后台。

相关回归入口为 `node mobile/tests/hot-update.mjs`、`node mobile/tests/action-lifecycle.mjs` 和 `ModuleBuildTestMain`。热更新回归在 Linux 上增加真实 action／supervise／status 进程链及安装会话退出后的存活检查，以模拟后台替代 Android JVM。`mobile/native/tests/module-swap.sh` 测试原子交换。这两项 Linux 原生检查要求 Root，使用隔离临时目录。测试与本地构建不代表已在手机管理器中验收。

`npm run mobile:build:tcp` 使用 `mobile/transport/tcp/` 构建旧 TCP 开发版本，不分发为 USB ADB 正式包。

构建命令均不刷机、不切换手机权限、不运行 ADB 安装或 USB 挂载。手机在线仅授权只读诊断，安装／Root 切换／试验挂载需按用户的具体授权执行。

## 输出与文档约定

| 路径 | 内容 |
| --- | --- |
| `release/` | 可交付安装包、模块 ZIP、校验文件 |
| `desktop/dist/`、`desktop/native/build/` | Windows 编译缓存与生成文件 |
| `network/build/` | 第三方下载缓存和两端的网络程序 |
| `mobile/build/`、`mobile/webui/dist/` | Android 编译、测试和界面产物 |
| `artifacts/test-results/`、`artifacts/design/`、`artifacts/backups/` | 本地验证输出、截图和保留备份 |
| `artifacts/development-notes/` | 本地排查、验证过程和发布草稿，不提交 |
| `docs/` | 当前开发和架构指南 |

生成目录和本地目录均不入库。用户数据和已有备份不作为清理对象。公开指南说明当前行为，版本变化写 `CHANGELOG.md`。单次排查和检查过程仅保留在本地 `artifacts/`。更新版本时分别维护 Windows 的根 package.json 和 package-lock.json，以及手机 `mobile/module/module.prop`。

排查 USB 回环问题时，`ProtocolTest.listenerRebind` 检查关闭待处理连接后能否立即重新绑定同一端口。`UsbModuleTest.diagnostics` 检查最近断开原因的字段范围。连接事件单独处理对端标识，不能把原始对端地址加入断开原因。
