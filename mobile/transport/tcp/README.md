# TCP 调试开发构建

这里保留早期系统 adbd TCP 传输的构建选择器与元数据，供兼容开发使用。日常安装请使用正式 USB ADB 模块，说明见 https://github.com/cinitdev/USBLink/blob/main/mobile/README.md 。

从仓库根目录运行 `npm run mobile:build:tcp`。它组合 `mobile/daemon/src/`、本目录的 `src/` 和共用 `mobile/module/` 模板，并覆盖本目录 `module.prop`；不会加入 USB ADB 的 TransportFactory 或 USB/IP 实现。

输出为 `release/USBLink-Mobile-<TCP版本>-arm64.zip`。它与 USB ADB 包使用同一个 `usblink-mobile` 模块 ID，不能同时安装；不用于证明 Windows 虚拟 USB、MTP 或其他 USB 功能可用。旧版 TCP 共享偏好不能授权自动开启 USB ADB 共享。

传输复用系统 adbd TCP 和原有本地端口保护、RSA 认证、共享恢复逻辑；没有重新引入无线调试 TLS 配对或桌面 ADB 管理功能。
