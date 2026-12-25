#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/bin/common.sh"
if [ -f "$MODDIR/disable" ] || [ -f "$MODDIR/remove" ]; then
  echo "模块已禁用或待卸载，请先在管理器启用。"
  exit 1
fi
echo "正在检查 USBLink 后台状态…"
find_flock || exit 1

service_ready() {
  result=$("$BUSYBOX" timeout 3 "$MODDIR/bin/usblinkctl" status 2>/dev/null)
  [ "$?" -eq 0 ] || return 1
  case "$result" in
    '{"ok":true,"data":{'*'}}') return 0;;
  esac
  return 1
}
ready_message() {
  echo "USBLink 控制服务已就绪，请打开模块 WebUI。"
  echo "Magisk 用户请在已获 Root 授权的 KsuWebUI 中选择 USBLink。"
}
seconds_now() {
  local seconds ignored
  read -r seconds ignored < /proc/uptime || return 1
  seconds=${seconds%%.*}
  case "$seconds" in ''|*[!0-9]*) return 1;; esac
  printf '%s\n' "$seconds"
}
worker_running() {
  owned_record "$(state_live supervisor.lock/pid)" supervisor ||
    owned_record "$(state_live daemon.pid)" daemon
}
if service_ready; then ready_message; exit 0; fi
started=$(seconds_now) || { echo '无法读取启动计时，请重试。'; exit 1; }
echo "正在恢复并启动 USBLink 后台；会持续显示进度，请稍候…"
launcher=$(launch_supervisor) || { echo '无法启动独立后台进程，请查看上面的错误。'; exit 1; }
case "$launcher" in ''|*[!0-9]*) echo '无法确认后台启动进程。'; exit 1;; esac
next_progress=3
while true; do
  if service_ready; then ready_message; exit 0; fi
  now=$(seconds_now) || { echo '无法读取启动计时，请稍后在 WebUI 检查状态。'; exit 1; }
  elapsed=$((now-started))
  # An existing supervisor may own the restart after the launcher exits. Its
  # verified identity, rather than this short-lived child, determines progress.
  if ! kill -0 "$launcher" 2>/dev/null && ! worker_running; then break; fi
  if [ "$elapsed" -ge 45 ]; then
    echo "USBLink 后台仍在启动或恢复中，尚未确认就绪（已等待 ${elapsed} 秒）。"
    echo "请稍后打开 WebUI 查看状态；无需重复点击操作或删除模块数据。"
    exit 1
  fi
  if [ "$elapsed" -ge "$next_progress" ]; then
    if owned_record "$(state_live daemon.pid)" daemon; then
      echo "后台进程已启动，正在等待状态就绪（${elapsed} 秒）…"
    else
      echo "正在清理上次运行并恢复后台（${elapsed} 秒）…"
    fi
    next_progress=$((elapsed+3))
  fi
  sleep 1
done
ERROR_FILE=$(state_live startup.error)
if [ -s "$ERROR_FILE" ]; then
  cat "$ERROR_FILE"
  exit 1
fi
echo "USBLink 后台启动已退出，未确认控制服务就绪。"
DAEMON_LOG=$(state_live daemon.log)
if [ -s "$DAEMON_LOG" ]; then
  # Print only the daemon's fixed JSON error, never arbitrary runtime/subprocess logs.
  grep -F -m 1 '{"ok":false,' "$DAEMON_LOG"
fi
echo "请检查模块启用状态和日志后重试；配对与历史数据已保留。"
exit 1
