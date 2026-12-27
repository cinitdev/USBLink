# USBLink Mobile

作者：**一只小柒夏**。Root 模块通过网络向 Windows USBLink 提供手机自身的 USB ADB 接口，让电脑已有的 ADB / Android Studio 可以调试、安装应用、传输文件。后台是由 `app_process` 加载的 DEX JAR，界面是 WebUI，没有独立 USBLink APK。

[下载正式版本](https://github.com/cinitdev/USBLink/releases/latest) · [项目首页](https://github.com/cinitdev/USBLink) · [开发指南](https://github.com/cinitdev/USBLink/blob/main/docs/development.md)

**建议两端一起更新至 0.4.3 或更高版本。** 默认 VNT，可选 EasyTier 2.6.4。两种方式均内置且免登录。已有 USBLink 配对码可继续使用，旧版 0.3.x 的传输协议不兼容。

## 支持范围

| 项目 | 要求或行为 |
| --- | --- |
| 手机 | Android 12 或更新版本（API 31+）、ARM64、已 Root |
| 管理器 | Magisk 20.4+、APatch、KernelSU 使用同一个 ZIP |
| WebUI | APatch／KernelSU 内置入口；Magisk 使用自行安装并授予 Root 的 KsuWebUI |
| 电脑 | Windows USBLink、usbip-win2 0.9.8.0+、现有 ADB 或 Android Studio |
| 调试 | 需要开启普通 USB 调试，并接受 Android RSA 电脑授权；无需无线调试或 `adb connect` |
| 并发 | 一部手机同时供一台电脑连接；一台电脑可同时连接多部手机 |

当前接口是 **Android ADB Interface**，不支持 MTP 便携存储、资源管理器浏览手机存储、Fastboot、外接 U 盘或外接手机共享。USB 枚举可能触发正常的 Windows 设备提示音。

用户反馈在骁龙和天玑设备上可用；CPU 品牌不是唯一兼容条件。Android 12+ 是安装门槛，具体 ROM、内核、Root 管理器及 adbd Root 组合仍需实机确认，不能仅由成功刷入判断全部功能兼容。

## 安装与使用

建议通过 Root 管理器安装。自 0.4.8 起，ZIP 还包含 [Magisk 标准 Recovery 入口](https://topjohnwu.github.io/Magisk/guides.html#magisk-module-installer)。在自定义 Recovery 中安装需要已安装 Magisk 20.4+，且能挂载并读取 `/data/adb/magisk`。该路径由 Magisk 负责安装，重启后加载模块。APatch 和 KernelSU 用户请在各自的管理器中安装。未在实体 Recovery 上验证。

1. 下载 `USBLink-Mobile-<版本>-arm64.zip`，在 Root 管理器内刷入。首次安装后重启手机。后续刷入会切换到包内版本并启动后台，联网和共享状态可在 WebUI 查看。
2. 打开模块 WebUI。Magisk 用户需另行安装并授权 [KsuWebUI](https://github.com/KOWX712/KsuWebUIStandalone)；模块不会替你下载 APK。
3. 手机开启系统“USB 调试”，在 USBLink 中创建网络，或使用电脑上的配对码加入同一个网络。
4. 首页选择共享方式，开启“共享这台手机”，等待实际共享状态就绪。只保存网络配置不会在共享关闭时联网。
5. 两端在 **设置 → 互联网组网核心** 选择相同的核心。默认 VNT，切换为 EasyTier 时不需要登录或另装客户端。
6. 电脑 USBLink 的连接页选择手机、点击连接设备。首次在手机允许 RSA 调试。若开启电脑访问限制，也需先在手机批准该电脑。
7. 在电脑执行原有 ADB 命令或使用 Android Studio。断线后由用户手动连接，模块不会自动重新挂载 USB。

切换组网核心前，请先关闭手机共享，断开电脑上的 USB 挂载并停止本机 USB 共享。切换保留配对码、历史和电脑访问设置。再次开启后仍需手动连接 USB。

EasyTier 采用无网卡模式，仅允许通过 USBLink 认证的设备建立应用通道。公共节点的可用性和带宽可能变化。两种核心不会同时运行，选择仅局域网时都不启动。

后台被手动结束后，可在 Root 管理器点击模块“操作”。确认当前版本的后台进程已启动就会返回，不等待联网或共享就绪。已有进程会直接复用，只有监督进程存在时不会误报成功。实际连接情况以 WebUI 为准。

### 首次安装与后续热更新

首次刷入采用管理器的开机加载流程，需要重启。正式目录尚无模块程序时，即使重复刷入也保持这个流程。手机已有正式安装的模块后，可在 Magisk／APatch／KernelSU 中覆盖刷入更新。即使旧版显示待更新、卡片只剩“卸载”，也可以覆盖刷入。

支持覆盖升级、降级和同版本重刷。请选用带新版更新脚本的目标 ZIP。安装流程由刷入的 ZIP 决定，旧版原始 ZIP 仍然使用其自带脚本。降级前请确认目标版本支持现有配置和数据库格式，管理器也需要允许刷入该版本。

安装程序会校验目标版本，停止原后台并核实控制锁已释放，把完整模块切换到 `/data/adb/modules/usblink-mobile/`，启动独立的监督进程和后台并核对构建标识。启动进程脱离安装器会话，关闭继承的文件描述符并使用系统挂载命名空间，安装页面关闭后仍可运行。

成功后，安装流程收起本次 `modules_update/usblink-mobile/` 并清理本模块的 `update` 标记。KernelSU 某些版本会在安装脚本退出后再写一次标记，模块会等这一步收尾。返回模块列表并重新打开 WebUI 可以查看实际运行版本。

如果安装界面提示正在等待调试设置恢复，请让原后台完成清理。安装器确认原后台释放运行锁后才切换版本。停止过程中发生错误且尚未切换时，安装器会在确认文件与进程状态安全后尝试重启原有后台，仍会明确报告升级失败。

旧版覆盖安装留下的 EasyTier 许可文件不会阻碍更新。模块会保留本机生成的有效网络标识 `bin/device_id`。请直接刷入修复包，无需手动移动旧模块文件或删除更新记录。

更新会中断共享和调试。本模块提供的 adbd Root 会按停止流程撤销，不会自动重新授予。共享偏好、配对码、批准名单、历史和限时截止时间保留。电脑需手动重新连接。目录切换后若无法确认目标版本的进程，会尝试回退，暂时没有网络不会触发回退。

上一版保存在 `/data/adb/usblink/backups/module-update/previous/`，更新记录临时存于 `runtime/module-update/`。同包重刷会继续中断的切换。若旧记录与当前安装不符，脚本会先验证正式目录，再将已失效的记录归档到 `backups/module-update/interrupted/`，只保留最近一份。文件损坏、另一安装正在进行或停机状态不明时会保留现场。首次安装、恢复模式和跨文件系统的旧式镜像管理器仍需重启。

已在 Redmi K70（Android 15、KernelSU 3.3.2）验证 0.4.6 → 0.4.7 热更新。Redmi K40（Android 12、APatch）验证过 0.3.49 → 0.3.51 和 0.4.4 → 0.4.5。其他管理器与 ROM 的具体表现仍需实机验证。模块只应用用户刷入的安装包，不在后台下载或执行网络脚本。

### 共享方式和状态

- **自动**优先通过局域网直接配对，异地使用所选核心直连或中继。VNT 公共服务面向体验，中继速度和可用性没有保证。网络核心只处理 USBLink 的连接，不接管手机的默认路由。
- **仅局域网**：不连接公网节点，同一 Wi-Fi／热点内可无互联网使用，仍沿用配对码与电脑访问控制。
- 正在共享时切换方式会要求确认中断；配对、批准名单和限时截止时间保留，电脑需手动重连。
- 关闭共享会结束会话、停止网络与监听、恢复模块负责的调试设置，保留配对码。再开启无需重启手机。
- 共享开关跨重启保存；开机准备期间显示实际准备状态。准备、在线和已被电脑挂载是不同阶段。
- 连接页显示实际路径、连接时长、收发计数和占用电脑；观测失效时显示待确认，不凭同一 Wi-Fi 名称推断局域网。

启停共享可能重启系统 adbd，中断已有调试。模块保留系统 USB 调试开关、RSA 认证和 SELinux；不会替换或启动电脑端 ADB 服务。

### 电脑访问与限时共享

连接页可给电脑备注、批准或禁止。访问控制使用独立签名身份，不能用同名电脑或相同 IP 冒领权限；启用“仅允许批准的电脑”前，先批准需要使用的电脑。禁止会结束对应会话，批准不会自动连接。

首页可设置不限时、预设时长或自定义时长。限时截止时间跨页面关闭及重启保留，到期结束会话、停止共享和网络，配对码不变。限时显示剩余倒计时，已共享时间作为辅助；不限时隐藏计时。手机深度休眠时不持有持续唤醒锁，唤醒后检查是否到期。

### adbd Root

首页“调试与权限”分别显示 adbd Root、USB 调试和 WebUI Shell Root。Shell 获得 `su` 授权不等于 adbd 已经以 Root 运行。

adbd Root 默认关闭，仅当前开机有效。支持时优先调用 KernelSU 原生能力，其他环境使用独立用户态适配。依据实际运行身份确认成功；其他工具提供的 Root 只读显示，不由 USBLink 接管或关闭。切换会重启 adbd、打断调试，失败不自动补试。停止模块时会尝试撤销本模块负责的改动。

已在 K40／Android 12／APatch 和 K70／Android 15／KernelSU 观察到开启后 UID 0；关闭恢复和其他 ROM 组合仍需分别验证。

## 历史、事件和隐私

“历史”使用 SQLite 保存最近 **200 条**命令，默认每页 **50 条**，列表取摘要，展开才读取完整命令与返回。记录模块实际观察到的 shell、安装、应用管理、push/pull 等操作，过滤 track-app、JDWP、SYNC 通道打开和文件探测。

同一电脑相邻、参数完全相同的命令只保留第一条及其返回，内部探测不打断相邻判断。中间出现其他实际命令后可再次记录。不会把不可观察的电脑本地文件路径或选项编造成完整原始命令。

返回内容有长度限制，包含可观察的 stdout、stderr、退出码或文件协议状态；截断会明确标注，不能以收到请求或通道关闭推断成功。不采集认证材料、文件载荷和交互按键，不为补全记录而重放命令。历史留在本机，不导入旧 JSON；返回文本仍可能包含个人信息，分享前请检查。

连接事件与命令历史分库存放，只记录连接／服务状态变化，同样保留 200 条、每页 50 条。设置中的诊断按需生成并脱敏，不包含配对码、密钥、序列号或 ADB 历史；不会自动重启、改权限或连接设备。

## 手机上的数据目录

```text
/data/adb/usblink/
├─ config/     配对、共享方式与偏好、电脑访问名单
├─ history/    adb-history.db 及 SQLite 配套文件
├─ runtime/    进程身份、状态快照、恢复记录
├─ logs/       模块日志、独立连接事件数据库
├─ control.flock
├─ supervisor.flock
└─ daemon.lock
```

升级保留配对、共享偏好和有效 SQLite 数据。旧平铺数据只做尽力整理，搬动失败时继续使用旧位置；不会为了目录整齐阻止服务启动。不要在模块运行时手动移动数据库或删除恢复记录，SQLite 的 WAL／SHM／journal 必须和数据库一起保留。已有历史归档可能位于 `backups/legacy/`。

0.4.0 不再依赖旧版的虚拟网卡和路由规则。升级时，确认系统没有残留的 17891 规则后，模块可以清理失效的 `mesh.route`。如果系统规则无法读取或归属不明，模块会保留记录并提示检查，避免误删其他应用的规则。

## 源码与构建

仓库内的 `mobile/` 按用途分类：

| 目录 | 职责 |
| --- | --- |
| `daemon/src`、`daemon/test` | 后台业务与主机测试 |
| `transport/usb` | 正式 USB/IP ADB 协议、模块适配和测试 |
| `transport/tcp` | 旧 TCP 开发构建，仅供开发兼容验证 |
| `module` | 共用安装与生命周期脚本、正式 USB 模块元数据、Recovery 安装入口 |
| `webui` | React 界面、原生桥接、前端测试 |
| `native` | adbd Root 原生源码与许可 |
| `scripts`、`tests` | 构建与脚本生命周期检查 |
| `../network` | 内置网络桥、VNT 构建脚本、两端的 EasyTier 下载清单和许可 |
| `build` | 本地编译／测试缓存，不入库 |

安装好编译工具后，在仓库根目录直接构建。首次构建会联网准备前端依赖与网络组件。

```powershell
npm run mobile:build
```

需要 Node.js、npm、Git Bash、Go、支持 Rust 2024 edition 的工具链及其 `aarch64-linux-android` 目标、JDK、Android SDK Platform 35、Build Tools 35.0.0 和 ARM64 Android NDK。详细环境见仓库 `docs/development.md`。正式构建输出 `release/USBLink-Mobile-<版本>-arm64.zip` 与 `.sha256`，版本来自 `mobile/module/module.prop`。本说明也随包提供。

`npm run mobile:build:tcp` 是明确分开的 TCP 开发入口，不作为 USB ADB 发布包；两种构建使用相同模块 ID，不能同时安装。旧脚本参数 `-UsbAdb` 及其别名 `-ExperimentalUsb` 保持兼容。

构建成功不等于已刷入、生效或完成真机验收。更新记录在仓库 `CHANGELOG.md`，第三方许可随模块放在 `licenses/`，adbd Root 原生源码随包放在 `sources/adb-root/`。
