# 安装器维护

`installer-template.nsi`、`utils.nsh` 和 `installer-zh.nsh` 基于 Tauri CLI `tauri-cli-v2.11.4` 的 [官方 NSIS 源码](https://github.com/tauri-apps/tauri/tree/tauri-cli-v2.11.4/crates/tauri-bundler/src/bundle/windows/nsis)，按 MIT 许可证使用，全文见 `LICENSE-TAURI-TEMPLATE.txt`。本项目直接调用 NSIS 编译本地模板，无需 Tauri CLI 或 Rust 安装器插件。

## 本地修改

- 升级默认直接覆盖程序文件，不调用旧卸载器；第二项才进入卸载向导。同版本默认保留配置重新安装。
- 维护页显示真实旧版本；静默/被动安装不读取未创建的单选控件。
- `installer-hooks.nsh` 检查当前用户应用进程和共享会话锁。用户点击“确定”后，由 C++20 辅助程序 `USBLinkSetupHelper.exe` 核对当前用户 SID 和文件名后结束主程序及历史便携版本进程；随后轮询确认进程和锁释放，最多等待约 5 秒。结束失败可重试/取消。
- 安装、卸载及启动旧卸载器前都使用相同检查。只有明确点击才结束进程；静默 `/S` 和被动 `/P` 遇占用以 1618 退出。提示说明强制结束跳过 USB 清理，下次启动处理遗留状态。保存和恢复检查所用寄存器，避免影响升级选项。
- 沿用原目录、快捷方式和 Windows 卸载注册；已启用的开机启动更新到安装后的主程序路径。
- 自定义语言源文件必须为 **UTF-8 无 BOM**；构建脚本为生成的语言文件添加 BOM。

- 安装新程序后，由安装器检查本账户的旧版 USBLink EasyTier 服务。仅在确认服务归属且 USB 空闲时请求管理员权限并移除该注册项。不主动断开 USB，遇到残留挂载或普通权限静默安装时转交下次程序启动清理。独立 QA 产品禁止执行真实迁移。
- 仅在用户选择启动或静默安装指定 `/R` 时才打开应用。辅助程序在非管理员账户下直接启动，提权环境下请求桌面 Explorer 以普通权限启动。

## 构建与回归

运行 `npm run desktop:build`。`scripts/build-windows.ps1` 调用 `desktop/installer/build.ps1` 生成 `desktop/native/build/release/bundle/nsis/USBLink_<版本>_x64-setup.exe`，核对版本与本次生成时间，然后完成交付：

1. 只对明确的安装包 EXE 设置显式 Medium 完整性标签，并用 Windows 标签 API 回读验证，不依赖系统语言或 `icacls` 输出文字。
2. 复制到 `release/USBLink-<版本>-x64-Setup.exe` 后再次处理标签；复制目标可能重新继承目录的 Low 标签，不能只检查源文件。
3. 比较源/目标 SHA-256，生成 `.sha256` 并复查两个标签与校验文件。任何检查失败均返回非零状态，不报告交付成功。

根因是本地沙箱目录的 Low 标签会让 EXE 以低完整性运行，无法写入正常 TEMP；NSIS 在 `.onInit` 之前就失败，因此不能依靠安装器初始化钩子修复。标签属于 NTFS 元数据，修正不改变安装包字节。流程不递归调整目录、不改 TEMP 或杀毒设置、不改为管理员安装，也不启动安装包；未知的更高完整性标签和链接路径会被拒绝，不擅自降低保护。

`npm run installer:package` 仅处理已构建的当前版本；`npm run installer:check` 只读复查，是发布前的检查入口。单独构建 NSIS 安装包后仍需运行 `installer:package`。请使用标准 x64 构建目录以免选中旧产物。权限不足需要在获准的 Windows 用户环境重跑，脚本不自动提权。

`npm run test:installer-artifacts` 在 `artifacts/test-results/` 的独立目录制造继承 Low 标签的惰性文件，覆盖检查拒绝、源/目标修正、更新与重复处理、内容/校验不匹配、缺失输入保护，包含中文/空格路径；只清理本次测试的已知文件，不运行 EXE，不接触已安装 USBLink。测试需要当前 Windows 用户有权修改测试文件标签。其他安装流程回归按下面的独立产品进行，不要在现有用户安装上运行全新安装测试。

`desktop/tests/installer-fixture.ps1` 从生成后的 NSIS 脚本派生独立的 `USBLinkInstallerQA` 测试产品，使用专用注册表、配置和 `artifacts/test-results/installer-flow-<版本>/install space`。测试必须始终在同一 Windows 用户环境执行（沙箱与宿主 HKCU 可能不同）。

按顺序执行 `Prepare`、`Baseline`、`Hold`、`SilentBlocked`；再打开生成的 `update-setup.exe` 检查升级默认项、取消后 `AssertBaseline`。重新打开安装器，确认结束进程，随后用 `AssertKilled`、`AssertUpdated` 核对自动继续更新。可用 `Hold -LockOnly` 验证未知进程持锁时不会误杀；应提示失败并允许取消，再执行 `Release`。最后执行 `Cleanup`。

测试安装器移除了完成页的运行复选框。测试 payload 是改名后的真实主程序，**不可运行**；运行检测仅用无害 holder 模拟。测试在旧程序中添加校验差异，核对新版文件确实替换；卸载标记用于证明直接更新没有调用旧卸载器。模拟配置和安装目录用户文件必须保留，快捷方式及开机启动必须指向原安装目录。

`Prepare` 拒绝覆盖现有测试目录、注册表或快捷方式；`Cleanup` 仅卸载测试产品、验证配置保留后删除测试数据，保留构建产物。测试不会关闭真实 USBLink 或操作 USB 驱动。真实产品全新安装的补充脚本为 `desktop/tests/installer-smoke.ps1`，需要没有现有 USBLink 安装的测试账户。
