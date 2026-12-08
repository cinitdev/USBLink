# 文档导航

当前使用方式看 README，开发方式看指南，版本变化和验收证据单独归档。旧记录不作为最新功能说明。

## 当前指南

- [项目介绍与安装](../README.md)
- [Android 模块使用](../mobile/README.md)
- [开发与构建](development.md)
- [架构、职责与旧路径对照](architecture.md)
- [本次目录整理与验证范围](reorganization-2026-12-08.md)
- [Windows 工程](../desktop/README.md)与[安装器维护](../desktop/src-tauri/INSTALLER.md)
- [WebUI 开发](../mobile/webui/README.md)
- [更新日志](../CHANGELOG.md)与[第三方许可](../THIRD_PARTY_NOTICES.md)

## 桌面记录

记录集中在 [desktop/](desktop/)：

- [多来源网络与独立挂载](desktop/multi-network-0.3.12-validation.md)
- [连接页重写](desktop/UI-0.3.17.md)、[配对管理与发现](desktop/UI-0.3.18.md)
- [升级后的旧会话](desktop/upgrade-session-0.3.19.md)
- [断流恢复](desktop/network-session-0.3.21-validation.md)
- [路由路径解析](desktop/path-display-0.3.26.md)
- [占用电脑显示](desktop/device-occupancy-0.3.27.md)

## 手机记录

记录集中在 [mobile/](mobile/)：

- 网络：[局域网发现](mobile/lan-0.3.42.md)、[共享方式](mobile/sharing-modes-0.3.43.md)、[启动准备](mobile/lan-startup-0.3.44.md)、[连接路径标签](mobile/path-labels-0.3.46.md)
- 界面：[四页 WebUI 重写](mobile/webui-0.3.41-design.md)、[异步桥接](mobile/webui-response-0.3.24-validation.md)
- 历史：[SQLite](mobile/history-sqlite-0.3.26-validation.md)、[命令过滤与去重](mobile/history-commands-0.3.27-validation.md)、[Android 数据库验证](mobile/history-android-0.3.31-validation.md)
- 权限：[管理器适配](mobile/root-managers-0.3.9-validation.md)、[adbd Root 集成](mobile/adbd-root-0.3.37-validation.md)、[K40 Root 挂载修复](mobile/adbd-root-0.3.38-validation.md)
- 会话：[访问管理与限时](mobile/sharing-access-0.3.40-validation.md)、[连接观察和诊断](mobile/connection-health-0.3.39-validation.md)
- 早期验证：[USB 用户态试验](mobile/userspace-usb-first-trial.md)、[模块初期检查](mobile/usb-adb-module-validation.md)

## 发布与归档

[releases/](releases/) 保留各版发布说明与发布检查；[archive/](archive/) 保存较早的汇总修复报告。最新可下载版本以 [GitHub Releases](https://github.com/cinitdev/USBLink/releases/latest) 为准，本地记录或版本号不代表已经发布。

每份验证记录只对其中明确写出的版本、设备和操作负责。主机检查、浏览器预览、ZIP 构建、管理器暂存和手机运行生效是不同结果，不能互相替代。
