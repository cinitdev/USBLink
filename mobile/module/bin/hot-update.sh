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
# EasyTier may create this private UUID after launch. Never accept a supplied
# identity from a ZIP or copy arbitrary files out of an older bin directory.
valid_device_id() {
  [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %u "$1")" = 0 ] &&
    [ "$(wc -c < "$1")" -eq 36 ] &&
    "$BUSYBOX" grep -Eq '^[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}$' "$1"
}
payload_valid() {
  local directory=$1 count actual optional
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
    $2~/[^A-Za-z0-9_.\/-]/ || $2~/(^|\/)\.\.?($|\/)/ || $2~/\/\// || $2=="bin/device_id" {exit 1}
    $2!~/^(action.sh|service.sh|uninstall.sh|module.prop|build.prop)$/ && $2!~/^(bin|lib|webroot|licenses|sources)\/.+/ {exit 1}
    seen[$2]++ {exit 1}
    END {for (i in required) if (!(required[i] in seen)) exit 1}
  ' "$directory/payload.sha256" || return 1
  (cd "$directory" && "$BUSYBOX" sha256sum -c payload.sha256 >/dev/null 2>&1) || return 1
  count=$(wc -l < "$directory/payload.sha256")
  if [ "$directory" = "$ACTIVE" ]; then
    # Count without the generated identity so creation during startup cannot
    # change the result between find and the optional file checks.
    actual=$("$BUSYBOX" find "$directory" -type f ! -path "$directory/bin/device_id" | wc -l)
    [ ! -e "$directory/bin/device_id" ] || valid_device_id "$directory/bin/device_id" || return 1
    # KernelSU can overlay a newer release without removing older notices.
    # A notice listed in this build must still count and match its hash.
    for optional in licenses/EasyTier-NOTICE.md licenses/EasyTier-manifest.json licenses/LICENSE-EasyTier.txt licenses/LICENSE-GPL-3.0.txt; do
      if [ -f "$directory/$optional" ] && ! grep -Fq "  $optional" "$directory/payload.sha256"; then
        actual=$((actual-1))
      fi
    done
  else
    actual=$("$BUSYBOX" find "$directory" -type f | wc -l)
  fi
  # Most managers omit META-INF. Count only the two known installer files
  # when a manager extracted them. Unknown files still invalidate the stage.
  for optional in payload.sha256 customize.sh README.md .usblink-installing update disable remove skip_mount \
    META-INF/com/google/android/update-binary META-INF/com/google/android/updater-script; do
    [ ! -f "$directory/$optional" ] || actual=$((actual-1))
  done
  [ "$actual" -eq "$count" ]
}
discard() {
  case "$1" in "$WORK"|"$ORIGIN"|"$BACKUP/previous"|"$BACKUP/interrupted"|"$WORK/staged"|"$WORK/candidate") ;; *) return 1;; esac
  [ ! -e "$1" ] || { plain_tree "$1" && rm -rf "$1"; }
}
lock_runtime() {
  exec 8>"$STATE/control.flock" || return 1
  if [ "$1" = immediate ]; then
    "$BUSYBOX" flock -n 8 8>&8 || return 1
  else
    lock_control || return 1
  fi
  exec 9>"$STATE/supervisor.flock" || return 1
  "$BUSYBOX" flock -n 9 9>&9 || return 1
  [ "$("$PENDING/bin/module-swap" daemon-owner)" = 0 ] || return 1
  "$PENDING/bin/module-swap" workers-absent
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
  echo '正在停止当前版本并恢复本模块的调试设置…'
  : > "$WORK/quiesce" || return 1
  # Older stop.sh rejects a damaged route journal even after reboot. Only
  # retire it with both locks, no workers and no matching kernel rule.
  if [ -f "$STATE/runtime/mesh.route" ] || [ -f "$STATE/mesh.route" ]; then
    (lock_runtime && clear_route stale-only) || :
  fi
  if [ -f "$ACTIVE/bin/stop.sh" ]; then
    service_script "$PENDING/bin/stop.sh" "$ACTIVE" 2>&1 || return 1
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
# A failed stop can leave a formerly live installation offline. Restore only
# that exact old payload, with no other worker or lock owner and no new stage.
# Never run a second stop, retry the upgrade or attach USB from this path.
recover_before_exchange() {
  local count=0
  unlock_runtime
  this_install "$PENDING" && module_enabled &&
    [ "$(directory_id "$ACTIVE")" = "$(cat "$WORK/old-directory")" ] &&
    restore_origin "$ACTIVE" || return 1
  rm -f "$WORK/quiesce" || return 1
  [ "$was_running" = 1 ] && [ -f "$(state_live stopping)" ] || return 1
  payload_valid "$ACTIVE" && [ "$PAYLOAD_ID" = "$before_build" ] || return 1
  lock_runtime immediate || return 1
  module_enabled && this_install "$PENDING" || return 1
  unlock_runtime
  "$SWAP" start-service 7>&- >/dev/null || return 1
  while [ "$count" -lt 80 ]; do
    if [ ! -f "$(state_live stopping)" ] &&
       owned_record "$(state_live supervisor.lock/pid)" supervisor &&
       owned_record "$(state_live daemon.pid)" daemon; then
      return 0
    fi
    count=$((count+1))
    sleep 0.1
  done
  return 1
}
running_target() {
  daemon_started "$TARGET"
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

# A manager reboot or a manual recovery can replace the active payload without
# finishing a previous directory exchange. Only retire the local journal after
# independently verifying the entire live payload. Never move the manager stage.
reconcile_update() {
  local requested=$1 prior live installed next
  [ -f "$WORK/prepared" ] || return 0
  prior=$(cat "$WORK/target" 2>/dev/null) || return 1
  case "$prior" in ''|*[!0-9a-f]*) return 1;; esac
  [ "${#prior}" -eq 32 ] || return 1
  live=$(build_id "$ACTIVE")
  installed=$(directory_id "$ACTIVE") || return 1
  next=$(cat "$WORK/new-directory" 2>/dev/null)
  # Resume a genuine interruption of this build. If the same payload was
  # copied over the original directory the exchange has already been superseded.
  if [ "$prior" = "$requested" ]; then
    if [ -z "$next" ] || [ "$installed" = "$next" ]; then return 0; fi
    if [ "$live" != "$prior" ] && [ "$installed" = "$(cat "$WORK/old-directory")" ]; then return 0; fi
  fi
  [ ! -e "$WORK/quiesce" ] || fail '上次更新在停机期间中断，请重新刷入上次的安装包。'
  payload_valid "$ACTIVE" && [ "$PAYLOAD_ID" = "$live" ] ||
    fail '正式目录的文件与原版本清单不符，无法归档旧更新记录。已保留当前版本。'
  if [ -f "$WORK/verified" ] && [ "$live" = "$prior" ] && [ ! -e "$WORK/candidate" ]; then
    discard "$WORK" && discard "$ORIGIN"
    return $?
  fi
  [ ! -L "$STATE/backups" ] && mkdir -p "$STATE/backups" && canonical_directory "$STATE/backups" || return 1
  mkdir -p "$BACKUP" && canonical_directory "$BACKUP" || return 1
  discard "$BACKUP/interrupted" && [ ! -L "$BACKUP/interrupted" ] && mkdir "$BACKUP/interrupted" || return 1
  if [ -d "$ORIGIN" ]; then mv "$ORIGIN" "$BACKUP/interrupted/update-origin" || return 1; fi
  if ! mv "$WORK" "$BACKUP/interrupted/module-update"; then
    [ ! -d "$BACKUP/interrupted/update-origin" ] || mv "$BACKUP/interrupted/update-origin" "$ORIGIN"
    return 1
  fi
  echo '正式模块已校验，已归档上一次中断的更新。'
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
  echo "USBLink $(build_version "$ACTIVE") 已在正式目录生效，后台进程已启动。联网状态请查看 WebUI，原有连接需在电脑上手动重连。"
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
  cd "$PENDING" && payload_valid "$PENDING" && [ "$PAYLOAD_ID" = "$3" ] || fail '安装包文件不完整或校验失败，保留当前版本。'
  echo "准备切换 USBLink $(build_version "$ACTIVE" 2>/dev/null) → $PAYLOAD_VERSION"
  mkdir -p "$ACTIVE" && canonical_directory "$ACTIVE" || fail '正式目录身份无法确认。'
  # Image-based managers can put the module and our transaction on different
  # filesystems. Let their normal boot installer own such an installation.
  [ "$(stat -c %d "$ACTIVE")" = "$(stat -c %d "$STATE/runtime")" ] || exit 75
  plain_tree "$ACTIVE" || fail '正式目录含链接或额外挂载，无法安全切换。'
  reconcile_update "$3" || fail '无法核实中断更新的正式文件或停机状态，已保留恢复记录。'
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
    meta="$WORK/candidate/META-INF/com/google/android"
    rm -f "$WORK/candidate/.usblink-installing" "$meta/update-binary" "$meta/updater-script" || exit 1
    payload_valid "$WORK/candidate" && [ "$PAYLOAD_ID" = "$TARGET" ] || fail '候选文件校验失败。'
    if [ -e "$ACTIVE/bin/device_id" ]; then
      valid_device_id "$ACTIVE/bin/device_id" &&
        cat "$ACTIVE/bin/device_id" > "$WORK/candidate/bin/device_id" &&
        chmod 0600 "$WORK/candidate/bin/device_id" && valid_device_id "$WORK/candidate/bin/device_id" ||
        fail '无法确认旧版网络设备标识，已保留原版本。'
    fi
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
  before_build=$(build_id "$ACTIVE")
  was_running=0
  if [ ! -e "$(state_live stopping)" ] && owned_record "$(state_live daemon.pid)" daemon; then
    was_running=1
  fi
  if ! stop_runtime; then
    if recover_before_exchange; then
      fail '旧后台清理未完成，未切换版本。已重新启动原版本进程，请在 WebUI 检查共享状态。'
    fi
    fail '旧后台或调试设置尚未安全清理，文件未切换。已保留恢复记录。'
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
  echo '正在启动目标版本的后台进程…'
  [ -f "$WORK/quiesce" ] || stop_runtime || fail '无法停止仍在使用旧构建的后台。'
  start_current
fi
if ! running_target || ! payload_valid "$ACTIVE" || [ "$PAYLOAD_ID" != "$TARGET" ]; then
  echo '未确认目标版本进程或文件，正在恢复刷入前的版本…'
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
    fail '安装包中的版本启动失败，已恢复刷入前的文件。'
  fi
  fail '未确认目标版本的后台进程，已保留恢复文件，请重新刷入同一个 ZIP。'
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
    echo "USBLink $PAYLOAD_VERSION 后台进程已启动，正在完成 KernelSU 安装收尾。";;
  *) fail '未知的安装收尾方式。';;
esac
