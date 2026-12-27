#!/system/bin/sh
MODDIR=$1
[ "$MODDIR" = /data/adb/modules/usblink-mobile ] || exit 1
# During an upgrade use the incoming cleanup code with the running payload's
# paths and JAR. This also repairs shutdown of versions predating this fix.
TOOLS=${0%/*}
. "$TOOLS/common.sh"
mkdir -p "$STATE" || exit 1
chmod 0700 "$STATE" || exit 1
find_flock || exit 1
exec 8>"$STATE/control.flock" || exit 1
lock_control || { echo '启动操作仍在进行，停止尚未完成，请重试。' >&2; exit 1; }
: > "$(state_live stopping)" || exit 1
take_supervisor_lock || exit 1
failed=0
daemon_record=$(state_live daemon.pid)
stop_record "$daemon_record" daemon || failed=1
stop_record "$(state_live mesh.pid)" mesh || failed=1
if [ "$failed" -eq 0 ]; then
  wait_daemon_exit "$TOOLS/module-swap" "$daemon_record" && restore_adb || failed=1
fi
if [ "$failed" -eq 0 ]; then
  clear_route || failed=1
  clear_rpc_rule || failed=1
fi
if [ "$failed" -ne 0 ]; then
  echo '无法确认所有共享进程或网络规则已清理，请重试停止。' >&2
  exit 1
fi
rm -f "$(state_live startup.error)"
