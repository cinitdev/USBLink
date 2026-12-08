# Windows 桌面端

React + Vite 前端、Tauri 2 / Rust 后端，默认交付中文 NSIS 安装包。用户安装与连接步骤见[项目首页](../README.md)，构建环境见[开发指南](../docs/development.md)。

## 目录

| 目录或文件 | 职责 |
| --- | --- |
| `src/` | 界面组件、连接状态与数据模型 |
| `src-tauri/src/` | USB 共享／挂载、组网、认证、设备属性及 Windows 集成 |
| `src-tauri/tauri.conf.json` | 原生窗口、前端入口、资源与安装器配置 |
| `src-tauri/installer-*.ns*` | 安装、升级、卸载流程与中文文本 |
| `src-tauri/vendor/` | 未修改的 EasyTier Windows 组件与许可 |
| `tests/unit/` | 前端纯逻辑测试 |
| `tests/ui-*.mjs` | 浏览器回归工具，需本地预览和 Playwright 环境 |
| `tests/installer-*.ps1` | 安装器制品／流程检查，不能随意在用户现有安装上运行 |
| `dist/`、`src-tauri/target/`、`src-tauri/gen/` | 自动生成内容，不手工维护、不提交 |

## 根目录命令

```powershell
npm run dev
npm test
npm run build
npm run tauri:dev
npm run tauri:build
npm run installer:check
```

浏览器预览位于 `http://127.0.0.1:5173/`，不会执行真实 USB 操作；原生开发运行才连接 Rust 后端。预览参数如 `?android=usb&multi=1&lan=1&sharing=unlimited` 只影响示例数据。

Tauri 从 `desktop/` 运行，通过根目录 npm 脚本构建前端；最终安装包集中在根目录 `release/`。仍使用一个根 `package.json` 和锁文件，不在此重复安装依赖。安装器完整性标签、校验和、独立安装测试边界见[安装器维护](src-tauri/INSTALLER.md)。

## 维护边界

新功能应保持来源地址加 USB 身份的隔离、独立挂载、单设备断开和不限成员数量。物理共享与远程接收分开管理；接收的虚拟 USB 不能重新共享。

挂载始终由用户发起，只提交一次 `--once`；确认轮询不重发。在线状态依据配对认证响应，网络／服务可达不能代替应用在线。桌面退出及启动清理有状态核验，不能为了快速退出跳过错误。

源码组织与模块职责见[架构说明](../docs/architecture.md)，历次桌面验证在 [docs/desktop](../docs/desktop/)。
