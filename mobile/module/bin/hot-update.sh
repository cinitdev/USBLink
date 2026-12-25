#!/system/bin/sh
# This updater operates only on USBLink's manager staging directory. It never
# downloads code or modifies pairing, history, access rules or sharing intent.
ACTIVE=/data/adb/modules/usblink-mobile
PENDING=/data/adb/modules_update/usblink-mobile
STATE=/data/adb/usblink
WORK=$STATE/runtime/module-update
ORIGIN=$STATE/runtime/update-origin
BACKUP=$STATE/backups/module-update
MODDIR=$ACTIVE
. "${0%/*}/common.sh"
umask 077

fail() { echo "USBLink 更新未完成：$1" >&2; exit 1; }
canonical_directory() {
  [ -d "$1" ] && [ ! -L "$1" ] && [ "$(readlink -f "$1")" = "$1" ] &&
    [ "$(stat -c %u "$1")" = 0 ]
}
plain_tree() {
  local unusual
  canonical_directory "$1" || return 1
  unusual=$("$BUSYBOX" find "$1" ! -type d ! -type f -print) && [ -z "$unusual" ] || return 1
  # Mounted payloads cannot be safely exchanged or later removed as directories.
  "$BUSYBOX" awk -v p="$1" '$2==p || index($2,p "/")==1 {bad=1} END {exit bad}' /proc/mounts
}
build_id() { sed -n 's/^buildId=\([0-9a-f]*\)$/\1/p' "$1/build.prop" 2>/dev/null; }
build_version() { sed -n 's/^version=\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)$/\1/p' "$1/build.prop"; }
payload_valid() {
  local directory=$1 count actual
  plain_tree "$directory" || return 1
  [ -f "$directory/payload.sha256" ] && [ -f "$directory/build.prop" ] || return 1
  grep -Fxq 'id=usblink-mobile' "$directory/module.prop" || return 1
  grep -Fxq 'updateFormat=1' "$directory/build.prop" || return 1
  PAYLOAD_ID=$(build_id "$directory")
  [ "${#PAYLOAD_ID}" -eq 32 ] || return 1
  PAYLOAD_VERSION=$(build_version "$directory")
  [ -n "$PAYLOAD_VERSION" ] && grep -Fxq "version=$PAYLOAD_VERSION" "$directory/module.prop" || return 1
  # Validate paths before sha256sum follows them. No absolute paths, traversal,
  # duplicate records, executable hooks outside the approved module layout, or links.
  "$BUSYBOX" awk '
    BEGIN {split("action.sh service.sh uninstall.sh module.prop build.prop bin/common.sh bin/stop.sh bin/supervise.sh bin/usblinkctl bin/hot-update.sh bin/module-swap lib/usblink-daemon.jar webroot/index.html", required)}
    NF!=2 || length($1)!=64 || $1~/[^0-9a-f]/ {exit 1}
    $2~/[^A-Za-z0-9_.\/-]/ || $2~/(^|\/)\.\.?($|\/)/ || $2~/\/\// {exit 1}
    $2!~/^(action.sh|service.sh|uninstall.sh|module.prop|build.prop)$/ && $2!~/^(bin|lib|webroot|licenses|sources)\/.+/ {exit 1}
    seen[$2]++ {exit 1}
    END {for (i in required) if (!(required[i] in seen)) exit 1}
  ' "$directory/payload.sha256" || return 1
  (cd "$directory" && "$BUSYBOX" sha256sum -c payload.sha256 >/dev/null 2>&1) || return 1
  count=$(wc -l < "$directory/payload.sha256")
  actual=$("$BUSYBOX" find "$directory" -type f | wc -l)
  for optional in payload.sha256 customize.sh README.md .usblink-installing update disable remove skip_mount; do
    [ ! -f "$directory/$optional" ] || actual=$((actual-1))
  done
  [ "$actual" -eq "$count" ]
}
discard() {
  case "$1" in "$WORK"|"$ORIGIN"|"$BACKUP/previous"|"$WORK/staged"|"$WORK/candidate") ;; *) return 1;; esac
  [ ! -e "$1" ] || { plain_tree "$1" && rm -rf "$1"; }
}
lock_runtime() {
  exec 8>"$STATE/control.flock" || return 1
  lock_control || return 1
  exec 9>"$STATE/supervisor.flock" || return 1
  "$BUSYBOX" flock -n 9 9>&9 || return 1
  runtime_workers_absent
}
unlock_runtime() { exec 8>&-; exec 9>&-; }
service_script() {
  local current init
  current=$(readlink /proc/self/ns/mnt 2>/dev/null)
  init=$(readlink /proc/1/ns/mnt 2>/dev/null)
  if [ -n "$init" ] && [ -n "$current" ] && [ "$init" != "$current" ]; then
    # The supervisor outlives the manager's temporary mount namespace.
    "$BUSYBOX" nsenter -t 1 -m -- /system/bin/sh "$@" 7>&-
  else
    /system/bin/sh "$@" 7>&-
  fi
}
stop_runtime() {
  echo '正在停止旧会话并恢复本模块的调试设置…'
  : > "$WORK/quiesce" || return 1
  # Older stop.sh rejects a damaged route journal even after reboot. Only
  # retire it with both locks, no workers and no matching kernel rule.
  if [ -f "$STATE/runtime/mesh.route" ] || [ -f "$STATE/mesh.route" ]; then
    (lock_runtime && clear_route stale-only) || :
  fi
  if [ -f "$ACTIVE/bin/stop.sh" ]; then
    service_script "$ACTIVE/bin/stop.sh" "$ACTIVE" || return 1
  else
    runtime_workers_absent || return 1
  fi
  lock_runtime
}
restore_origin() {
  local directory=$1 hash
  [ -f "$ORIGIN/jar.sha256" ] && [ -f "$directory/lib/usblink-daemon.jar" ] || return 0
  hash=$("$BUSYBOX" sha256sum "$directory/lib/usblink-daemon.jar"); hash=${hash%% *}
  [ "$(cat "$ORIGIN/jar.sha256")" = "$hash" ] || return 0
  for name in module.prop action.sh; do
    [ ! -f "$ORIGIN/$name" ] || cp -p "$ORIGIN/$name" "$directory/$name" || return 1
  done
}
start_current() {
  rm -f "$WORK/quiesce" || return 1
  unlock_runtime
  service_script "$ACTIVE/action.sh" --start-current
}
running_target() {
  local response
  owned_record "$(state_live supervisor.lock/pid)" supervisor || return 1
  response=$("$BUSYBOX" timeout 3 "$ACTIVE/bin/usblinkctl" status 7>&- 2>/dev/null) || return 1
  case "$response" in '{"ok":true,"data":{'*'}}') ;; *) return 1;; esac
  printf '%s\n' "$response" | grep -Fq '"buildId":"'"$TARGET"'"'
}
directory_id() { stat -c '%d:%i' "$1"; }
module_enabled() {
  [ ! -e "$ACTIVE/disable" ] && [ ! -e "$ACTIVE/remove" ] &&
    [ ! -e "$PENDING/disable" ] && [ ! -e "$PENDING/remove" ]
}
this_install() {
  [ -d "$1" ] && [ "$(build_id "$1")" = "$TARGET" ] &&
    [ "$(cat "$1/.usblink-installing" 2>/dev/null)" = "$INSTALL" ]
}
remember_origin() {
  local hash name
  [ -f "$ACTIVE/lib/usblink-daemon.jar" ] || return 0
  hash=$("$BUSYBOX" sha256sum "$ACTIVE/lib/usblink-daemon.jar") || return 1
  hash=${hash%% *}
  # 0.3.48 may already have replaced the displayed version and action. Its
  # original metadata was recorded before that manager finished staging.
  if [ "$(cat "$ORIGIN/jar.sha256" 2>/dev/null)" = "$hash" ]; then return 0; fi
  discard "$ORIGIN" && mkdir "$ORIGIN" || return 1
  for name in module.prop action.sh; do
    [ ! -f "$ACTIVE/$name" ] || cp -p "$ACTIVE/$name" "$ORIGIN/$name" || return 1
  done
  printf '%s\n' "$hash" > "$ORIGIN/jar.sha256"
}
finish_install() {
  this_install "$PENDING" && [ "$(build_id "$ACTIVE")" = "$TARGET" ] &&
    [ "$(cat "$WORK/verified" 2>/dev/null)" = "$INSTALL" ] || fail '暂存包或后台已更换，保留新一轮安装。'
  running_target || fail '安装收尾时后台已退出，暂存包与恢复记录已保留，请重新刷入。'
  # A killed finalizer may have retired the previous generation of this same ZIP.
  if [ -d "$WORK/staged" ]; then
    [ "$(build_id "$WORK/staged")" = "$TARGET" ] && discard "$WORK/staged" || fail '上一次暂存包身份无法确认。'
  fi
  mv "$PENDING" "$WORK/staged" || fail '无法收起本次暂存包。'
  if ! this_install "$WORK/staged"; then
    [ -e "$PENDING" ] || mv "$WORK/staged" "$PENDING"
    fail '另一轮安装已开始，保留其暂存文件。'
  fi
  [ ! -e "$PENDING" ] || fail '另一轮刷入已开始，保留管理器标记。'
  rm -f "$ACTIVE/update" || fail '无法清理本模块更新标记。'
  discard "$ORIGIN" && discard "$WORK" || fail '安装已生效，但更新工作目录清理未完成。'
  echo "USBLink $(build_version "$ACTIVE") 已在正式目录生效。请打开 WebUI；原有连接需在电脑上手动重连。"
}

[ "$(id -u)" = 0 ] || fail '需要 Root 管理器授权。'
find_flock || exit 1
mkdir -p "$STATE/runtime" || fail '无法创建更新工作目录。'
canonical_directory "$STATE" && canonical_directory "$STATE/runtime" || fail '数据目录身份无法确认。'
[ ! -e "$ORIGIN" ] || plain_tree "$ORIGIN" || fail '安装入口备份身份无法确认。'
[ ! -e "$WORK" ] || plain_tree "$WORK" || fail '更新工作目录身份无法确认。'
[ ! -L "$STATE/runtime/update.flock" ] || fail '更新锁不是普通文件。'
exec 7>"$STATE/runtime/update.flock" || exit 1
"$BUSYBOX" flock -n 7 7>&7 || fail '另一项更新正在进行，请等待完成。'

if [ "$1" = prepare ]; then
  module_enabled || fail '模块已禁用或待卸载，请先在管理器确认启用状态。'
  cd "$PENDING" && payload_valid "$PENDING" && [ "$PAYLOAD_ID" = "$3" ] || fail '新版文件不完整或校验失败，保留旧版。'
  mkdir -p "$ACTIVE" && canonical_directory "$ACTIVE" || fail '正式目录身份无法确认。'
  # Image-based managers can put the module and our transaction on different
  # filesystems. Let their normal boot installer own such an installation.
  [ "$(stat -c %d "$ACTIVE")" = "$(stat -c %d "$STATE/runtime")" ] || exit 75
  plain_tree "$ACTIVE" || fail '正式目录含链接或额外挂载，无法安全切换。'
  if [ -f "$WORK/prepared" ]; then
    if [ "$(cat "$WORK/target")" != "$PAYLOAD_ID" ]; then
      # Once backup/verification finished only manager bookkeeping may remain.
      if [ -f "$WORK/verified" ] && [ "$(build_id "$ACTIVE")" = "$(cat "$WORK/target")" ] && [ ! -d "$WORK/candidate" ]; then
        discard "$WORK" && discard "$ORIGIN" || fail '无法收起上一次已生效的更新。'
      else
        fail "上一次更新尚未完成，请先重新刷入构建 $(cat "$WORK/target") 对应的 ZIP。"
      fi
    fi
  fi
  [ -f "$WORK/prepared" ] || remember_origin || fail '无法保存旧版真实的模块信息。'
  [ "$(directory_id .)" = "$(directory_id "$PENDING")" ] &&
    write_record ./.usblink-installing "$2" || fail '无法标记本次刷入。'
  exit 0
fi

TARGET=$2
INSTALL=$3
case "$TARGET" in ''|*[!0-9a-f]*) fail '刷入标识无效。';; esac
[ "${#TARGET}" -eq 32 ] && this_install "$PENDING" || fail '已经不是本次暂存包。'
case "$1" in
  finish-ksud) finish_install; exit 0;;
  flash) ;;
  *) fail '更新只在刷入本包时执行。';;
esac
[ ! -e "$PENDING/customize.sh" ] && [ -f "$ACTIVE/update" ] || fail '管理器尚未完成本模块的解包收尾。'
module_enabled || fail '模块已禁用或待卸载。'
payload_valid "$PENDING" && [ "$PAYLOAD_ID" = "$TARGET" ] || fail '暂存包校验失败，未停止旧后台。'

if [ ! -f "$WORK/prepared" ]; then
  [ ! -e "$WORK/quiesce" ] || fail '更新记录不完整，已保留恢复文件。'
  discard "$WORK" && mkdir "$WORK" || fail '无法准备更新工作目录。'
  printf '%s\n' "$TARGET" > "$WORK/target" || exit 1
  if [ "$(build_id "$ACTIVE")" != "$TARGET" ] || ! payload_valid "$ACTIVE"; then
    cp -a "$PENDING" "$WORK/candidate" || fail '新版复制未完成。'
    rm -f "$WORK/candidate/.usblink-installing" || exit 1
    payload_valid "$WORK/candidate" && [ "$PAYLOAD_ID" = "$TARGET" ] || fail '候选文件校验失败。'
    chcon -R u:object_r:system_file:s0 "$WORK/candidate" || fail '无法设置模块文件标签。'
    directory_id "$WORK/candidate" > "$WORK/new-directory" && directory_id "$ACTIVE" > "$WORK/old-directory" || exit 1
  fi
  : > "$WORK/prepared" || exit 1
fi
[ "$(cat "$WORK/target")" = "$TARGET" ] || fail '已有其他构建的更新记录。'
SWAP=$PENDING/bin/module-swap
if [ -f "$WORK/new-directory" ] && [ "$(directory_id "$ACTIVE")" != "$(cat "$WORK/new-directory")" ]; then
  [ "$(directory_id "$ACTIVE")" = "$(cat "$WORK/old-directory")" ] &&
    [ "$(directory_id "$WORK/candidate")" = "$(cat "$WORK/new-directory")" ] || fail '正式目录或恢复副本已更换。'
  "$SWAP" check || fail '当前文件系统无法原子交换模块目录。'
  if ! stop_runtime; then
    rm -f "$WORK/quiesce"
    restore_origin "$ACTIVE"
    fail '旧后台或调试设置尚未安全清理，文件未切换。'
  fi
  module_enabled && this_install "$PENDING" || fail '模块或本次安装状态已变化，停止切换。'
  if ! "$SWAP" exchange; then
    restore_origin "$ACTIVE" || fail '无法恢复旧版元数据。'
    start_current
    fail '文件切换失败，已尝试恢复旧后台。'
  fi
fi

if [ -d "$WORK/candidate" ]; then
  restore_origin "$WORK/candidate" && rm -f "$WORK/candidate/update" || fail '旧版备份尚未恢复。'
fi
if ! running_target; then
  echo '正在启动后台并核对实际构建标识…'
  [ -f "$WORK/quiesce" ] || stop_runtime || fail '无法停止仍在使用旧构建的后台。'
  start_current
fi
if ! running_target || ! payload_valid "$ACTIVE" || [ "$PAYLOAD_ID" != "$TARGET" ]; then
  echo '未确认新版就绪，正在恢复旧版…'
  if [ -d "$WORK/candidate" ] && stop_runtime && "$SWAP" exchange; then
    if [ -e "$ACTIVE/action.sh" ]; then
      start_current || fail '旧版文件已恢复，但旧后台尚未确认就绪。'
    else
      rm -f "$WORK/quiesce"; unlock_runtime
    fi
    # Keep the failed candidate for diagnosis. A verified rollback must survive
    # reboot; the manager would otherwise install the failed stage at next boot.
    this_install "$PENDING" && mv "$PENDING" "$WORK/staged" && this_install "$WORK/staged" || fail '已回退，暂存包已变化，保留现场。'
    discard "$WORK/staged" && rm -f "$WORK/prepared" || fail '已回退，恢复记录尚未整理。'
    fail '新版启动失败，已恢复刷入前的文件。'
  fi
  fail '未确认新版后台，已保留恢复文件，请重新刷入同一个 ZIP。'
fi

this_install "$PENDING" && module_enabled || fail '安装代次或启用状态已变化，保留现场。'
if [ -f "$WORK/candidate/lib/usblink-daemon.jar" ]; then
  mkdir -p "$BACKUP" && canonical_directory "$BACKUP" || fail '备份目录身份无法确认。'
  discard "$BACKUP/previous" && mv "$WORK/candidate" "$BACKUP/previous" || fail '上一版备份保留失败。'
elif [ -d "$WORK/candidate" ]; then
  discard "$WORK/candidate" || fail '首次安装的临时目录清理失败。'
fi
printf '%s\n' "$INSTALL" > "$WORK/verified" || exit 1
case "$4" in
  inline) finish_install;;
  ksud)
    rm -f "$ACTIVE/update" || fail '无法交接 KernelSU 的更新标记。'
    # The directory swap and daemon check have already completed synchronously.
    # ksud still needs the staged module.prop; arm the one-shot notification
    # before returning to it, and retire only this exact generation afterwards.
    "$SWAP" watch-ksud "$TARGET" "$INSTALL" "$5" 7>&- || fail '无法监听 KernelSU 安装收尾，暂存包已保留。'
    echo "USBLink $PAYLOAD_VERSION 文件和后台已生效，正在完成 KernelSU 安装收尾。";;
  *) fail '未知的安装收尾方式。';;
esac
