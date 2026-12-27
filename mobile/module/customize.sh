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
usblink_prepare_flash() {
  USBLINK_STAGE=$MODPATH
  USBLINK_FINISH=inline
  if [ "$APATCH" != true ] && [ -z "$APATCH_VER_CODE" ] && { [ "$KSU" = true ] || [ -n "$KSU_VER_CODE" ]; }; then
    USBLINK_FINISH=ksud
    # ksud's normal install writes module.prop and update after this shell exits.
    # USBLink verifies startup itself so a failed service start fails the flash.
    MODULE_HOT_INSTALL_REQUEST=false
  fi
  USBLINK_BUILD=$(sed -n 's/^buildId=//p' "$USBLINK_STAGE/build.prop")
  # KernelSU's install screen may only show stdout. Keep the exact reason.
  /system/bin/sh "$USBLINK_STAGE/bin/hot-update.sh" prepare "$$" "$USBLINK_BUILD" 2>&1 || {
    if [ "$?" -eq 75 ]; then
      ui_print "管理器将正式模块放在独立镜像，此次更新已暂存，需重启应用。"
      return 0
    fi
    abort "USBLink 刷入准备失败，请查看上面的原因。"
  }
  USBLINK_INSTALL=$(cat "$USBLINK_STAGE/.usblink-installing") || abort "无法读取本次刷入标识。"
  case "$USBLINK_INSTALL" in "$$ "*) ;; *) ui_print "另一轮刷入已接管暂存目录。"; exit 1;; esac
  usblink_finish_flash() {
    trap - 0
    [ "$1" -eq 0 ] || exit "$1"
    [ "$(cat "$USBLINK_STAGE/.usblink-installing" 2>/dev/null)" = "$USBLINK_INSTALL" ] || { ui_print "USBLink 暂存包已变化，刷入中止。"; exit 1; }
    /system/bin/sh "$USBLINK_STAGE/bin/hot-update.sh" flash "$USBLINK_BUILD" "$USBLINK_INSTALL" "$USBLINK_FINISH" "${PPID:-0}"
    exit "$?"
  }
  # The managers source customize.sh, then copy display metadata and remove
  # install-only files. Their shell exit is the first synchronous commit point.
  trap 'usblink_finish_flash "$?"' 0
  ui_print "将切换到安装包中的 USBLink 版本，共享和调试会短暂断开。"
}
if [ ! -f /data/adb/modules/usblink-mobile/lib/usblink-daemon.jar ]; then
  ui_print "首次安装 USBLink，请重启手机后打开 WebUI。后续覆盖更新可免重启生效。"
elif [ "$BOOTMODE" = true ] && [ "$MODPATH" = /data/adb/modules_update/usblink-mobile ]; then
  usblink_prepare_flash
else
  ui_print "当前安装环境使用管理器的开机加载流程，模块将在 Android 下次启动时生效。"
fi
ui_print "日常共享开关无需重启手机。"
ui_print "首次使用请开启 USB 调试，在 WebUI 配置共享，无需插线。"
ui_print "启停共享可能重启系统 adbd，短暂中断已有调试连接。"
ui_print "adbd Root 默认关闭；可在 WebUI 显式开启，仅当前开机有效。"
ui_print "权限切换会中断已有调试；外部 Root 不由本模块接管。"
