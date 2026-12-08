# Mobile 0.3.41 · WebUI 设计与验证

日期：2026-12-06。用户要求使用 apple-design 重写 WebUI，同时保留原版配色。范围为 Android Root 模块中的 React WebUI，不照搬 iOS 专属手势、不新增原生 Apple 组件或 SF 字体资源。

## 设计取舍

目标：让用户快速确认这台手机的共享状态并操作共享、权限与电脑访问。只保留原配色和能力，重新设计四页的内容结构与进入方式。设备身份成为首页中心；操作和状态分开表达，详细配置放入独立任务弹层。

- 首页：移除旧蓝色概览卡，以手机图标、型号和实际状态居中排列；大号共享操作下为会话入口。调试与权限仍以 adbd Root 为首行，其后为 USB 调试、Shell Root。限时共享通过“自动结束共享”行进入编辑弹层，入口同时显示已共享／剩余时间。
- 连接：顶部紧凑网络入口，下面切换“当前会话／电脑访问”。会话独立显示电脑、路径、连接时长、双向速率和断开；访问列表点入后显示完整身份指纹、备注、批准与禁止。配对码、加入网络和同网设备按需进入弹层。
- 历史：搜索＋请求类型选择器；记录以时间、类别图标、命令和返回摘要排列，按日期分组。保留 50 条分页、清空确认和全库搜索；完整命令、输出仍只在展开后读取。
- 设置：版本身份 → 连接与服务／关于两个入口组。诊断、中继、共享行为、设备信息、运行环境和隐私各自打开任务弹层；不再把全部表单堆在主页面。
- 弹层：固定关闭入口、原生对话框焦点约束、Escape／遮罩退出，返回原按钮并恢复页面滚动；提交期间仍能关闭弹层。提交和错误反馈在弹层内部可见，关闭不取消或重放后台操作；配对码关闭或退到后台即隐藏。
- 窄屏与常规宽度均为单列；内容最大宽 680px，最窄 320px 检查。窄屏指标和限时预设可自动换行。导航为不透明圆角浮动栏，不增加模糊开销。

参考依据（apple-design 技能附带的 Apple HIG）：

- `layout.md › Visual hierarchy`：“Order content by relative importance.”、“Use progressive disclosure to make layouts cleaner and easier to interact with.”
- `lists-and-tables.md › Content`：“Keep item text succinct so row content is comfortable to read.”
- `tab-bars.md › Best practices`：“Don’t disable or hide tab bar buttons, even when their content is unavailable.”
- `accessibility.md › Vision`：“Support larger text sizes.”、“Strive to meet color contrast minimum standards.”
- `dark-mode.md › Best practices`：“Ensure that your app looks good in both appearance modes.”
- `sheets.md › Best practices`：“Display only one sheet at a time from the main interface.”、“Provide an alternative to the Done button.”

这是将通用原则用于 Android WebView；居中手机、浮动底栏、圆角尺度是本项目设计选择，不宣称为 Apple 强制规范。不增加 iOS 专属手势或不可操作的拖拽把手。

## 原配色与字体

所有原版语义颜色变量原值保留，按实际十六进制计算白色／藏蓝分组表面的对比度：

| 用途 | 浅色前景／表面 | 对比度 | 深色前景／表面 | 对比度 |
|---|---|---|---|---|
| 主要文字 | #182235 / #ffffff | 15.92:1 | #e8eefb / #1b293f | 12.58:1 |
| 次要文字 | #647086 / #ffffff | 5.00:1 | #a7b5cd / #1b293f | 7.06:1 |
| 操作文字 | #2f5fbd / #ffffff | 6.01:1 | #b1caff / #1b293f | 8.89:1 |

保留背景 #f5f8ff／#111b2e 和蓝色渐变。字体使用设备系统字体，中文回退 Noto Sans SC / Microsoft YaHei；页标题 2rem、设备名称 1.75rem、行标题 .9375rem、正文 .875rem、辅助信息 .6875–.75rem，命令使用系统等宽字体。按钮／开关／摘要至少 44px 高，不依靠颜色区分状态。遵循系统深浅色，不向生产页面添加主题开关。

## 验证

- 32 项已有 API、请求串行、Root 状态、连接观察单元检查通过。
- 既有浏览器导航回归通过：共享请求等待时四页可切换，只提交一次共享；50 条摘要、展开才加载长输出、转义结果、后台更新保留展开。
- 既有 Root 浏览器回归通过：单次确认、取消、外部 Root 只读、拥有的失败恢复、隐藏后观察失效、卸载后旧响应隔离。
- 首次共享点击浏览器回归通过：首次点击、重新打开、关闭、隐藏后失效、USB 调试关闭和观察过期六个场景。
- 预览交互核对：网络配对码显示／隐藏、电脑批准后反馈、限时保存后显示倒计时、Root 说明与取消确认、中继非法输入校验、连接诊断。弹层 Escape 关闭后焦点恢复到入口，打开期间锁定背景滚动；操作等待时关闭弹层仍能切页。
- 开发专用 `tests/design-preview.html` 用生产 CSS 规则检查深色、减少动态效果与 200% 字体；只允许显式 preview 示例，未打进生产入口。真实页面仍跟随系统。
- 320px 窄屏／200% 字体下检查四页：无页面级横向溢出，可见按钮高度至少 44px；修正设置页标题过度挤压。390px 正常字号检查了四页布局与藏蓝连接页。截图位于忽略的 `mobile/build/webui-0.3.41-rewrite-*.jpg`。
- 浅色／深色原语义十六进制颜色变量保留。模块产物为 `release/USBLink-Mobile-0.3.41-usb-adb-arm64.zip`，包校验值见同名 `.sha256`；本记录不嵌入构建前校验值。
- 本次不操作真实手机、不切换权限或挂载 USB。桌面代码及后台 Java 协议无改动，浏览器结果不等于各 Root 管理器真机 WebView 验收。
