# Windows 0.3.26 路径显示回归

## 原因

0.3.25 将路由策略改为 `latency_first=false`，并新增运行配置读取。EasyTier 2.6.4 的 [gen_default_flags / TomlConfigLoader::dump](https://github.com/EasyTier/EasyTier/blob/v2.6.4/easytier/src/common/config.rs) 将 false 作为默认值，序列化时仅保留与默认值不同的 flags。因此新服务的 `node config` 通常不包含 `latency_first` 字段。

USBLink 原解析器要求该字段必须存在，缺失就直接结束路径观察，所有设备保持 `unknown`。这不是用“路径待确认”证明实际连接断开，也不能用当前开发电脑的异网结果推断用户笔记本的局域网。

## 修正

- CLI 的 JSON 字符串只解码一次，再用 TOML 解析；移除手工替换转义与逐行取值。
- 必须先解析到有效 flags 表，省略路由字段才按已内置版本的 false 默认值处理。显式 true/false 均保留；无效布尔类型、重复字段、损坏配置或命令失败不推断任何路径。
- 继续读取真实路由、下一跳及已选连接端点，不将模式或延迟当作 LAN 的证据。
- 复用 Cargo.lock 已有的 toml 0.9.12，不升级第三方网络组件，不更改手机模块、共享模式、配对或 USB 挂载流程。

## 验证

执行 `cargo test --offline offline_easytier_connector_interop -- --ignored --nocapture`，使用内置 EasyTier 二进制启动两台独立回环节点，关闭 TUN、公网节点及 STUN，并采用实际生产 CLI 参数读取运行配置。旧实现返回 `None` 而非 `Some(false)`，确定性失败；修复后默认 false、显式 true 两种真实输出及回环互通通过。临时进程由测试结束时清理，未停止或重配正在运行的 EasyTier。

`cargo test --offline mesh_path -- --nocapture` 通过默认字段省略、显式开关、配置注释、转义字符串、错误类型、重复键和损坏 TOML 检查，并保持原有路径解析检查。未将这个隔离检查当作用户笔记本/K40 的真机网络验收。

交付 `release/USBLink-0.3.26-x64-Setup.exe` 和 SHA-256 校验文件；手机沿用 0.3.44，本次未安装、刷入或发布 GitHub。
