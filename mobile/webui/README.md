# 手机 WebUI 开发

模块内的 React 界面，复用仓库根目录的 npm 依赖。保留蓝白／藏蓝配色，页面为设备、连接、历史、设置；布局采用设备中心首页、分段会话／访问名单和任务弹层。当前使用说明以 [Mobile README](../README.md) 为准，设计过程见[记录](../../docs/mobile/webui-0.3.41-design.md)。

## 入口

在仓库根目录运行：

```powershell
npm run mobile:dev
npm run mobile:webui:build
npm run mobile:webui:test
```

显式演示地址：`http://127.0.0.1:5174/?preview=1&usb=1&history=1&health=1`。演示数据只在内存中；没有 `preview=1` 的普通浏览器不得模拟真实模块成功。

产物位于 `mobile/webui/dist/`，模块构建复制到 ZIP 的 `webroot/`。`tests/*.html` 与 JSX 回归页面不进入生产包。

## 文件职责

| 文件 | 内容 |
| --- | --- |
| `src/main.jsx` | 四页导航、共享状态与异步操作协调 |
| `src/api.mjs`、`src/request-flow.mjs` | 原生桥接、请求生命周期与预览适配 |
| `src/device-overview.jsx`、`src/sharing-*.jsx` | 首页、共享方式和限时设置 |
| `src/adb-root.jsx`、`src/home-debug.jsx` | 实际 adbd 权限、USB 调试和 WebUI Shell 检测 |
| `src/connections-page.jsx`、`src/connection-*.jsx` | 会话、访问、网络路径、事件和诊断 |
| `src/history.jsx`、`src/history-model.mjs` | 200 条保留／50 条分页的命令历史 |
| `src/settings-page.jsx`、`src/ui.jsx`、`src/styles.css` | 设置、共用控件与主题 |
| `tests/` | 状态模型、桥接测试、浏览器回归页面 |

## 交互约束

优先使用宿主提供的异步 `ksu.spawn`，保留 exec-only 宿主兼容；不能在超时或失败后换接口重放变更。常规观察读取有进程身份和时效约束的轻量状态，不因轮询启动 Java 客户端，不让旧响应覆盖新操作结果。

共享或网络启动期间保留底栏导航；隐藏页面停止界面观察，恢复可见时静默更新。配对信息不放浏览器持久化，历史只按文本显示、展开时加载输出。Root、共享意愿、网络就绪和真实挂载必须独立展示。

浏览器回归只验证页面与模拟桥接，不能代替 APatch／KernelSU／KsuWebUI 宿主及真机连接验证。
