#!/system/bin/sh
ui_print "USBLink Mobile · Magisk / APatch / KernelSU"
[ "$ARCH" = "arm64" ] || abort "仅支持 arm64 手机"
case "$API" in ''|*[!0-9]*) abort "无法识别 Android 版本，需要 Android 12 或更高版本";; esac
[ "$API" -ge 31 ] || abort "需要 Android 12 或更高版本，当前系统无法安装此模块"
if [ "$APATCH" = "true" ] || [ -n "$APATCH_VER_CODE" ]; then
  ui_print "已识别 APatch"
elif [ "$KSU" = "true" ] || [ -n "$KSU_VER_CODE" ]; then
  ui_print "已识别 KernelSU"
elif [ -n "$MAGISK_VER_CODE" ]; then
  case "$MAGISK_VER_CODE" in *[!0-9]*) abort "无法识别 Magisk 版本，请更新 Magisk 后安装";; esac
  [ "$MAGISK_VER_CODE" -ge 20400 ] || abort "需要 Magisk 20.4 或更新版本"
  ui_print "已识别 Magisk"
  ui_print "Magisk 请使用 KsuWebUI 打开本模块界面，并授予该应用 Root 权限。"
else
  abort "请使用 Magisk、APatch 或 KernelSU 管理器安装"
fi
set_perm_recursive "$MODPATH/bin" 0 0 0755 0755
set_perm_recursive "$MODPATH/lib" 0 0 0755 0644
set_perm_recursive "$MODPATH/webroot" 0 0 0755 0644
for script in service.sh action.sh uninstall.sh; do
  set_perm "$MODPATH/$script" 0 0 0755
done
ui_print "安装后可点击操作启动；若管理器提示重启，请按提示完成首次安装。"
ui_print "日常共享开关无需重启手机。"
ui_print "首次使用请开启 USB 调试，在 WebUI 配置共享，无需插线。"
ui_print "启停共享可能重启系统 adbd，短暂中断已有调试连接。"
ui_print "adbd Root 默认关闭；可在 WebUI 显式开启，仅当前开机有效。"
ui_print "权限切换会中断已有调试；外部 Root 不由本模块接管。"
