# Windows 桌面端

React + Vite 前端由 C++20、Win32 和 WebView2 加载，默认交付中文 NSIS 安装包。用户安装与连接步骤见[项目首页](../README.md)，构建环境见[开发指南](../docs/development.md)。

## 目录

| 目录或文件 | 职责 |
| --- | --- |
| `src/` | 界面组件、连接状态与数据模型 |
| `native/src/` | 原生窗口、USB 共享与挂载、组网、认证、设备属性和 Windows 集成 |
| `native/CMakeLists.txt`、`native/tests/` | 原生编译、资源嵌入和隔离测试 |
| `installer/`、`native/setup-helper.cpp` | 安装、升级、卸载、进程检查和中文文本 |
| `../network/` | 内置 VNT、EasyTier 程序、离线局域网与 USB/IP 转发 |
| `tests/unit/` | 前端纯逻辑测试 |
| `tests/ui-*.mjs` | 浏览器回归工具，需本地预览和 Playwright 环境 |
| `tests/installer-*.ps1` | 安装器制品／流程检查，不能随意在用户现有安装上运行 |
| `dist/`、`native/build/` | 生成内容和依赖缓存，不提交 |

## 根目录命令

```powershell
npm run dev
npm test
npm run build
npm run desktop:test
npm run desktop:dev
npm run desktop:build
npm run installer:check
```

浏览器预览位于 `http://127.0.0.1:5173/`，不会执行真实 USB 操作。原生开发运行会连接 C++ 后端。预览参数如 `?android=usb&multi=1&lan=1&sharing=unlimited` 只影响示例数据。

原生程序直接嵌入前端资源和网络组件，启动网络时只提取需要的程序并核对文件。安装包输出在根目录 `release/`。根目录统一维护 npm 依赖。安装器完整性标签、校验和、独立安装测试边界见[安装器维护](installer/INSTALLER.md)。

## 维护边界

新功能应保持来源地址加 USB 身份的隔离、独立挂载、单设备断开和不限成员数量。物理共享与远程接收分开管理；接收的虚拟 USB 不能重新共享。

挂载始终由用户发起，只提交一次 `--once`；确认轮询不重发。在线状态依据配对认证响应，网络／服务可达不能代替应用在线。桌面退出及启动清理有状态核验，不能为了快速退出跳过错误。

源码组织与模块职责见[架构说明](../docs/architecture.md)。
