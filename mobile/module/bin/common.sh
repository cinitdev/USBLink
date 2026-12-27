#!/system/bin/sh
STATE=/data/adb/usblink
umask 077

# Module data lives in config/history/runtime/logs when it can be moved there.
# Resolution needs no layout marker: an existing file stays usable in place, and
# a new file is created in its group only when that directory exists. Nothing
# here may block startup; a failed tidy-up only leaves files where they were.
state_group() {
  case "$1" in
    mesh.json|sharing.json|network-mode.json) STATE_GROUP=config;;
    adb-history.db|adb-history.db-wal|adb-history.db-shm|adb-history.db-journal) STATE_GROUP=history;;
    adbd-tcp.json|mesh.toml|mesh.route|daemon.pid|mesh.pid|status.snapshot|stopping|supervisor.lock/pid) STATE_GROUP=runtime;;
    daemon.log|daemon.previous.log|daemon.stderr.log|daemon.previous.stderr.log|startup.error) STATE_GROUP=logs;;
    *) STATE_GROUP=;;
  esac
}

# live: current runtime state, so a newer organized copy wins over a stale one.
# data: persistent data, so a legacy flat file keeps winning until it is moved.
state_path() {
  local name=$1 order=$2 group canonical legacy
  state_group "$name"
  group=$STATE_GROUP
  [ -n "$group" ] || { printf '%s/%s\n' "$STATE" "$name"; return; }
  canonical=$STATE/$group/$name
  legacy=$STATE/$name
  if [ "$order" = live ]; then
    if [ -e "$canonical" ]; then printf '%s\n' "$canonical"; return; fi
    if [ -e "$legacy" ]; then printf '%s\n' "$legacy"; return; fi
  else
    if [ -e "$legacy" ]; then printf '%s\n' "$legacy"; return; fi
    if [ -e "$canonical" ]; then printf '%s\n' "$canonical"; return; fi
  fi
  if [ -d "$STATE/$group" ]; then printf '%s\n' "$canonical"; else printf '%s\n' "$legacy"; fi
}
state_live() { state_path "$1" live; }
state_file() { state_path "$1" data; }

find_flock() {
  # These are the managers' own binaries; never use a WebUI-provided path.
  for BUSYBOX in /data/adb/ap/bin/busybox /data/adb/ksu/bin/busybox /data/adb/magisk/busybox; do
    [ -x "$BUSYBOX" ] && "$BUSYBOX" --list 2>/dev/null | grep -Fxq flock && return 0
  done
  BUSYBOX=
  echo '管理器缺少 BusyBox flock，无法安全启动或停止守护服务。请更新 Magisk / APatch / KernelSU。' >&2
  return 1
}

launch_supervisor() {
  # The launcher closes manager descriptors, leaves its session and enters
  # init's mount namespace before executing the supervisor.
  "$MODDIR/bin/module-swap" start-service
}

lock_control() {
  local count=0
  # BusyBox flock has no portable -w option; bound retries of its nonblocking mode.
  # Android mksh marks exec-opened descriptors close-on-exec. Explicitly pass fd 8
  # to flock; the parent keeps the same open file description and therefore the lock.
  while ! "$BUSYBOX" flock -n 8 8>&8; do
    [ "$count" -ge 150 ] && return 1
    sleep 0.1
    count=$((count+1))
  done
}

start_time() {
  local fields
  case "$1" in ''|*[!0-9]*) return 1;; esac
  [ -r "/proc/$1/stat" ] || return 1
  # comm may contain spaces: starttime is field 20 after the closing parenthesis.
  IFS= read -r fields < "/proc/$1/stat" || return 1
  case "$fields" in *') '*) fields=${fields##*) };; *) return 1;; esac
  set -- $fields
  [ "$#" -ge 20 ] || return 1
  shift 19
  printf '%s\n' "$1"
}

write_record() {
  local stamp
  stamp=$(start_time "$2") || return 1
  case "$stamp" in ''|*[!0-9]*) return 1;; esac
  printf '%s %s\n' "$2" "$stamp" > "$1.new" && mv -f "$1.new" "$1"
}

record_well_formed() {
  local pid stamp extra
  read -r pid stamp extra < "$1" || return 1
  case "$pid:$stamp" in *[!0-9:]*|:*|*::*|*:) return 1;; esac
  [ -z "$extra" ] && [ "$pid" -gt 1 ]
}

# Called only while holding both startup locks. Never infer that an unknown PID
# is safe to kill. A malformed record can be retired only with no module workers.
runtime_workers_absent() {
  local proc args executable
  for proc in /proc/[0-9]*; do
    [ "${proc##*/}" = "$$" ] && continue
    args=$(tr '\000' '\n' < "$proc/cmdline" 2>/dev/null) || {
      [ ! -d "$proc" ] && continue
      return 1
    }
    [ -n "$args" ] || continue
    executable=$(readlink "$proc/exe" 2>/dev/null) || {
      [ ! -d "$proc" ] && continue
      return 1
    }
    case "$executable" in "$MODDIR/bin/usblink-net"|"$MODDIR/bin/usblink-net (deleted)"|"$MODDIR/bin/easytier-core"|"$MODDIR/bin/easytier-core (deleted)") return 1;; esac
    printf '%s\n' "$args" | grep -Fxq -e usblink-mobile -e --nice-name=usblink-mobile \
      -e "$MODDIR/bin/mesh-run.sh" -e "$MODDIR/bin/supervise.sh" && return 1
  done
  return 0
}

# Tidy-up guard: report a module worker only on positive evidence. Unreadable
# entries of unrelated system processes must not keep the directory untidy.
module_workers_absent() {
  local proc args executable
  for proc in /proc/[0-9]*; do
    [ "${proc##*/}" = "$$" ] && continue
    args=$(tr '\000' '\n' < "$proc/cmdline" 2>/dev/null) || continue
    [ -n "$args" ] || continue
    printf '%s\n' "$args" | grep -Fxq -e usblink-mobile -e --nice-name=usblink-mobile \
      -e "$MODDIR/bin/mesh-run.sh" -e "$MODDIR/bin/supervise.sh" && return 1
    executable=$(readlink "$proc/exe" 2>/dev/null) || continue
    case "$executable" in "$MODDIR/bin/usblink-net"|"$MODDIR/bin/usblink-net (deleted)"|"$MODDIR/bin/easytier-core"|"$MODDIR/bin/easytier-core (deleted)") return 1;; esac
  done
  return 0
}

# One best-effort tidy-up per start: move flat files into their group. It always
# returns 0 and skips everything while a module process is alive, so a failure or
# a running service can never block startup. Existing targets are never replaced.
state_needs_organization() {
  local group name
  for group in config history runtime logs; do
    [ -d "$STATE/$group" ] || return 0
  done
  for name in mesh.json sharing.json network-mode.json adbd-tcp.json mesh.toml mesh.route \
              daemon.pid mesh.pid status.snapshot stopping \
              daemon.log daemon.previous.log daemon.stderr.log daemon.previous.stderr.log startup.error \
              adb-history.db adb-history.db-wal adb-history.db-shm adb-history.db-journal \
              adb-history.jsonl adb-root-preference.json adb-root-recovery.json; do
    [ ! -f "$STATE/$name" ] || return 0
  done
  [ ! -d "$STATE/supervisor.lock" ] || return 0
  [ ! -e "$STATE/config/layout.version" ] && [ ! -e "$STATE/config/layout.version.new" ] || return 0
  for name in "$STATE"/recovery-*; do
    [ ! -d "$name" ] || return 0
  done
  return 1
}

organize_state() {
  local name group from to stamp
  # Most starts have no legacy files. Avoid forking commands for every /proc PID
  # while holding the startup lock when there is nothing to move.
  state_needs_organization || return 0
  module_workers_absent || return 0
  for group in config history runtime logs; do
    mkdir -p "$STATE/$group" 2>/dev/null || return 0
  done
  stamp=$(date +%s)
  # The flat database is the copy the previous version used. Keep it as the live
  # one and retire an older organized copy into backups; never overwrite either.
  if [ -f "$STATE/adb-history.db" ]; then
    if [ -f "$STATE/history/adb-history.db" ]; then
      mkdir -p "$STATE/backups/legacy/db-$stamp" 2>/dev/null
      for name in adb-history.db adb-history.db-wal adb-history.db-shm adb-history.db-journal; do
        [ ! -f "$STATE/history/$name" ] || mv "$STATE/history/$name" "$STATE/backups/legacy/db-$stamp/" 2>/dev/null || :
      done
    fi
    if [ ! -e "$STATE/history/adb-history.db" ]; then
      for name in adb-history.db-wal adb-history.db-shm adb-history.db-journal adb-history.db; do
        [ -f "$STATE/$name" ] && [ ! -L "$STATE/$name" ] || continue
        [ ! -e "$STATE/history/$name" ] || continue
        mv "$STATE/$name" "$STATE/history/$name" 2>/dev/null || :
      done
    fi
  fi
  for name in mesh.json sharing.json network-mode.json adbd-tcp.json mesh.toml mesh.route \
              daemon.pid mesh.pid status.snapshot stopping \
              daemon.log daemon.previous.log daemon.stderr.log daemon.previous.stderr.log startup.error; do
    state_group "$name"
    group=$STATE_GROUP
    from=$STATE/$name; to=$STATE/$group/$name
    [ -f "$from" ] && [ ! -L "$from" ] || continue
    if [ -e "$to" ] || [ -L "$to" ]; then
      [ -f "$to" ] || continue
      # Identical leftovers are duplicates. A different organized copy is older
      # (the flat one was in use), so retire it instead of overwriting anything.
      cmp -s "$from" "$to" 2>/dev/null && { rm -f "$from" 2>/dev/null; continue; }
      mkdir -p "$STATE/backups/legacy/conflict-$stamp" 2>/dev/null || continue
      mv "$to" "$STATE/backups/legacy/conflict-$stamp/" 2>/dev/null || continue
    fi
    [ ! -e "$to" ] && [ ! -L "$to" ] || continue
    mv "$from" "$to" 2>/dev/null || :
  done
  if [ -d "$STATE/supervisor.lock" ]; then
    for name in pid pid.new; do
      [ -f "$STATE/supervisor.lock/$name" ] || continue
      [ ! -e "$STATE/runtime/supervisor.lock/$name" ] || continue
      mkdir -p "$STATE/runtime/supervisor.lock" 2>/dev/null || break
      mv "$STATE/supervisor.lock/$name" "$STATE/runtime/supervisor.lock/$name" 2>/dev/null || :
    done
    rmdir "$STATE/supervisor.lock" 2>/dev/null || :
  fi
  for name in "$STATE"/recovery-*; do
    [ -d "$name" ] && [ ! -L "$name" ] || continue
    [ ! -e "$STATE/backups/${name##*/}" ] || continue
    mkdir -p "$STATE/backups" 2>/dev/null || break
    mv "$name" "$STATE/backups/" 2>/dev/null || :
  done
  # Superseded JSON/Root files are archived, never read or imported.
  for name in adb-history.jsonl adb-root-preference.json adb-root-recovery.json; do
    [ -f "$STATE/$name" ] && [ ! -L "$STATE/$name" ] || continue
    [ ! -e "$STATE/backups/legacy/$name" ] || continue
    mkdir -p "$STATE/backups/legacy" 2>/dev/null || continue
    mv "$STATE/$name" "$STATE/backups/legacy/$name" 2>/dev/null || :
  done
  rm -f "$STATE/config/layout.version" "$STATE/config/layout.version.new" 2>/dev/null || :
  return 0
}

recover_runtime_records() {
  local file damaged=0 backup daemon_pid mesh_pid supervisor_pid
  daemon_pid=$(state_live daemon.pid)
  mesh_pid=$(state_live mesh.pid)
  supervisor_pid=$(state_live supervisor.lock/pid)
  for file in "$daemon_pid" "$mesh_pid" "$supervisor_pid"; do
    [ ! -f "$file" ] || record_well_formed "$file" || damaged=1
  done
  [ "$damaged" -eq 1 ] || return 0
  runtime_workers_absent || { echo '运行记录损坏，但仍有模块进程或无法确认进程状态；已保留记录，未终止任何进程。' >&2; return 1; }
  mkdir -p "$STATE/backups" || return 1
  backup="$STATE/backups/recovery-$(date +%s)-$$"
  mkdir "$backup" || return 1
  for file in "$daemon_pid" "$mesh_pid" "$supervisor_pid"; do
    [ -f "$file" ] || continue
    record_well_formed "$file" && continue
    case "$file" in */supervisor.lock/pid) mv "$file" "$backup/supervisor.pid" || return 1;;
      *) mv "$file" "$backup/" || return 1;; esac
  done
  file=$(state_live status.snapshot)
  [ ! -f "$file" ] || mv "$file" "$backup/" || return 1
  file=$(state_live startup.error)
  [ ! -f "$file" ] || mv "$file" "$backup/" || return 1
  # Pairing, preferences, history and adbd recovery journals are never touched.
}

# 0: same living process; 1: absent, exited, or PID reused; 2: cannot verify.
record_current() {
  local extra fields
  [ -f "$1" ] || return 1
  read -r RECORD_PID RECORD_STAMP extra < "$1" || { [ -f "$1" ] || return 1; return 2; }
  case "$RECORD_PID:$RECORD_STAMP" in *[!0-9:]*|:*|*:) return 2;; esac
  [ -z "$extra" ] && [ "$RECORD_PID" -gt 1 ] || return 2
  [ -d "/proc/$RECORD_PID" ] || return 1
  # Sample state and start ticks together. The process may exit at any point.
  IFS= read -r fields < "/proc/$RECORD_PID/stat" || { [ -d "/proc/$RECORD_PID" ] || return 1; return 2; }
  case "$fields" in *') '*) fields=${fields##*) };; *) return 2;; esac
  set -- $fields
  [ "$#" -ge 20 ] || return 2
  case "${20}" in ''|*[!0-9]*) return 2;; esac
  [ "${20}" = "$RECORD_STAMP" ] && [ "$1" != Z ] || return 1
  RECORD_PARENT=$2
  return 0
}

has_arg() { tr '\000' '\n' < "/proc/$RECORD_PID/cmdline" | grep -Fxq -- "$1"; }

owned_record() {
  local executable
  record_current "$1" || return 1
  [ -r "/proc/$RECORD_PID/cmdline" ] || return 1
  executable=$(readlink "/proc/$RECORD_PID/exe") || return 1
  case "$2" in
    mesh)
      case "$executable" in
        "$MODDIR/bin/usblink-net"|"$MODDIR/bin/usblink-net (deleted)") has_arg "$MODDIR/bin/usblink-net" || return 1;;
        "$MODDIR/bin/easytier-core"|"$MODDIR/bin/easytier-core (deleted)") has_arg "$(state_file mesh.toml)" || return 1;;
        /system/bin/sh|/system/bin/mksh) has_arg "$MODDIR/bin/mesh-run.sh" && has_arg "$MODDIR" || return 1;;
        *) return 1;;
      esac;;
    daemon)
      case "$executable" in /system/bin/app_process|/system/bin/app_process32|/system/bin/app_process64) ;; *) return 1;; esac
      # Accept both app_process startup argv and its later rewritten process title.
      has_arg usblink-mobile || { has_arg --nice-name=usblink-mobile && has_arg io.usblink.mobile.Main && has_arg serve && has_arg "$MODDIR" && has_arg "$STATE"; } || return 1;;
    restore)
      case "$executable" in /system/bin/app_process|/system/bin/app_process32|/system/bin/app_process64) ;; *) return 1;; esac
      has_arg usblink-restore || { has_arg --nice-name=usblink-restore && has_arg io.usblink.mobile.Main && has_arg restore-adb && has_arg "$STATE"; } || return 1;;
    supervisor)
      case "$executable" in /system/bin/sh|/system/bin/mksh) ;; *) return 1;; esac
      has_arg "$MODDIR/bin/supervise.sh" && has_arg "$MODDIR" || return 1;;
    *) return 1;;
  esac
  kill -0 "$RECORD_PID" 2>/dev/null
}

# The supervisor passes the build it actually started to app_process. A
# controller snapshot can be delayed by network startup and is not a launch
# acknowledgement. Never accept a supervisor alone or a recycled daemon PID.
daemon_started() {
  local expected=$1 daemon supervisor pid stamp parent
  [ "${#expected}" -eq 32 ] || return 1
  case "$expected" in *[!0-9a-f]*) return 1;; esac
  [ ! -e "$(state_live stopping)" ] && [ ! -e "$MODDIR/disable" ] && [ ! -e "$MODDIR/remove" ] || return 1
  supervisor=$(state_live supervisor.lock/pid)
  daemon=$(state_live daemon.pid)
  owned_record "$supervisor" supervisor || return 1
  parent=$RECORD_PID
  owned_record "$daemon" daemon || return 1
  pid=$RECORD_PID; stamp=$RECORD_STAMP
  [ "$RECORD_PARENT" = "$parent" ] || return 1
  tr '\000' '\n' < "/proc/$pid/environ" 2>/dev/null | grep -Fxq "USBLINK_BUILD_ID=$expected" || return 1
  record_current "$daemon" && [ "$RECORD_PID:$RECORD_STAMP" = "$pid:$stamp" ]
}

remove_same_record() {
  [ "$(cat "$1" 2>/dev/null)" = "$2" ] && rm -f "$1"
  return 0
}

stop_record() {
  local record kind saved count result force_at=30
  record=$1; kind=$2
  # Never kill the supervisor while it is waiting for restore-adb. The
  # installer takes ownership only after its lifetime lock is released.
  [ "$kind" != supervisor ] && [ "$kind" != restore ] || return 1
  # The controller shutdown hook can spend eight seconds restoring adbd.
  [ "$kind" != daemon ] || force_at=100
  [ -f "$record" ] || return 0
  saved=$(cat "$record") || { [ ! -f "$record" ] && return 0; return 1; }
  # A newly forked child can be between exec and its final process title.
  count=0
  while ! owned_record "$record" "$kind"; do
    record_current "$record"; result=$?
    [ "$result" -eq 1 ] && { remove_same_record "$record" "$saved"; return 0; }
    [ "$result" -eq 2 ] && return 1
    [ "$count" -ge 10 ] && return 1
    sleep 0.1
    count=$((count+1))
  done
  [ "$RECORD_PID $RECORD_STAMP" = "$saved" ] || return 1
  kill -TERM "$RECORD_PID" 2>/dev/null
  count=0
  while [ "$count" -lt $((force_at+20)) ]; do
    record_current "$record"; result=$?
    [ "$result" -eq 1 ] && { remove_same_record "$record" "$saved"; return 0; }
    [ "$result" -eq 2 ] && return 1
    [ "$RECORD_PID $RECORD_STAMP" = "$saved" ] || return 1
    if [ "$count" -eq "$force_at" ]; then
      if ! owned_record "$record" "$kind"; then
        record_current "$record"; result=$?
        [ "$result" -eq 1 ] && { remove_same_record "$record" "$saved"; return 0; }
        return 1
      fi
      [ "$RECORD_PID $RECORD_STAMP" = "$saved" ] || return 1
      kill -KILL "$RECORD_PID" 2>/dev/null
    fi
    sleep 0.1
    count=$((count+1))
  done
  # Never erase the only cleanup record while the process is still present.
  echo "无法确认 USBLink $kind 进程已退出，请重试停止。" >&2
  return 1
}

# The caller owns control.flock and has published stopping. Allow the old
# supervisor to drain its own children, including releases predating this
# installer. A missing PID file alone does not transfer cleanup ownership.
take_supervisor_lock() {
  local record count=0 result
  record=$(state_live supervisor.lock/pid)
  exec 9>"$STATE/supervisor.flock" || return 1
  if owned_record "$record" supervisor; then
    kill -TERM "$RECORD_PID" 2>/dev/null || :
  fi
  while ! "$BUSYBOX" flock -n 9 9>&9; do
    if [ "$count" -ge 180 ]; then
      echo '旧监督进程尚未交还运行锁，未强制终止恢复程序。' >&2
      return 1
    fi
    if [ "$count" -eq 30 ]; then echo '旧后台正在退出，等待调试设置恢复完成…'; fi
    sleep 0.1
    count=$((count+1))
  done
  # A very old supervisor may predate the flock protocol. Do not run a
  # competing cleanup unless its recorded process has also exited.
  record_current "$record"; result=$?
  [ "$result" -eq 1 ] || { echo '旧监督进程的退出状态无法确认。' >&2; return 1; }
}

# Called under control.flock with the supervisor stopped. The legacy service
# can lose daemon.pid during shutdown while its Java FileLock is still held.
# A lock holder is never enough by itself to authorize a signal.
wait_daemon_exit() {
  local helper=$1 record=$2 owner count=0 proof limit=20
  while [ "$count" -lt "$limit" ]; do
    owner=$("$helper" daemon-owner) || return 1
    case "$owner" in 0) return 0;; ''|*[!0-9]*|1) return 1;; esac
    if [ "$count" -eq 3 ]; then
      proof="$record.exit-$$"
      if write_record "$proof" "$owner" && [ "$("$helper" daemon-owner)" = "$owner" ]; then
        if owned_record "$proof" restore; then
          # A previous installer could leave this helper orphaned. It owns
          # the same Java lock as the daemon but must never receive a signal.
          limit=120
          echo '正在等待已有的调试恢复程序释放控制锁…'
        elif [ ! -e "$record" ] && owned_record "$proof" daemon; then
          stop_record "$proof" daemon || { rm -f "$proof"; return 1; }
        fi
      fi
      rm -f "$proof"
    fi
    count=$((count+1))
    sleep 0.1
  done
  echo "控制锁仍被进程 $owner 占用，未继续恢复调试设置或切换模块。" >&2
  return 1
}

# A successful but empty/truncated listing cannot prove that a rule is gone.
# Return one unambiguous selector, or "absent" for a readable table without it.
route_selector() {
  local rules priority from source to dest lookup table proto value extra
  local local_rule=0 found=absent
  rules=$(/system/bin/ip -4 rule show 2>/dev/null) || return 1
  while IFS=' 	' read -r priority from source to dest lookup table proto value extra; do
    case "$priority" in
      0:) local_rule=1;;
      17891:)
        [ "$found" = absent ] && [ "$from" = from ] && [ "$to" = to ] || return 1
        case "$source" in all|0.0.0.0/0) ;; *) return 1;; esac
        case "$lookup:$table" in lookup:main|lookup:254|table:main|table:254) ;; *) return 1;; esac
        case "$proto" in
          '') ;;
          proto|protocol) [ -n "$value" ] && [ -z "$extra" ] || return 1;;
          *) return 1;;
        esac
        case "$dest" in ''|*[!0-9./]*) return 1;; esac
        found=$dest;;
    esac
  done <<EOF
$rules
EOF
  [ "$local_rule" -eq 1 ] || return 1
  printf '%s\n' "$found"
}

clear_route() {
  local prefix selector address mask octet a b c d record size
  record=$(state_file mesh.route)
  [ ! -L "$record" ] || return 1
  [ -e "$record" ] || return 0
  [ -f "$record" ] && [ ! -f "$(state_live mesh.pid)" ] || return 1
  selector=$(route_selector) || return 1
  # A battery shutdown can leave a zero-filled journal even though the new
  # kernel has no such rule. Only the derived journal needs retiring then.
  if [ "$selector" = absent ]; then
    rm -f "$record"
    return $?
  fi
  [ "${1:-}" != stale-only ] || return 1
  size=$(wc -c < "$record") || return 1
  [ "$size" -le 64 ] || return 1
  # Shell command substitution can silently strip embedded NULs.
  prefix=$(tr '\000' '?' < "$record") || return 1
  [ "$prefix" = "$selector" ] || return 1
  case "$prefix" in ''|*[!0-9./]*|*/*/*) return 1;; */*) ;; *) return 1;; esac
  address=${prefix%/*}; mask=${prefix##*/}
  case "$mask" in ''|*[!0-9]*) return 1;; esac
  [ "$mask" -ge 16 ] && [ "$mask" -le 30 ] || return 1
  local IFS=.
  set -- $address
  [ "$#" -eq 4 ] || return 1
  a=$1; b=$2; c=$3; d=$4
  for octet in "$a" "$b" "$c" "$d"; do
    case "$octet" in ''|*[!0-9]*) return 1;; esac
    [ "$octet" -le 255 ] || return 1
  done
  [ "$a" -eq 10 ] || { [ "$a" -eq 172 ] && [ "$b" -ge 16 ] && [ "$b" -le 31 ]; } || { [ "$a" -eq 192 ] && [ "$b" -eq 168 ]; } || return 1
  /system/bin/ip -4 rule del priority 17891 to "$prefix" lookup main >/dev/null 2>&1 || :
  [ "$(route_selector)" = absent ] || return 1
  rm -f "$record"
}

clear_rpc_rule() {
  # The caller must first confirm EasyTier has stopped; never expose a live RPC port.
  [ ! -f "$(state_live mesh.pid)" ] || return 1
  if /system/bin/iptables -w 3 -C OUTPUT -d 127.0.0.1/32 -p tcp --dport 15891:15892 -m owner ! --uid-owner 0 -m comment --comment usblink-easy-local -j REJECT >/dev/null 2>&1; then
    /system/bin/iptables -w 3 -D OUTPUT -d 127.0.0.1/32 -p tcp --dport 15891:15892 -m owner ! --uid-owner 0 -m comment --comment usblink-easy-local -j REJECT || return 1
  fi
  /system/bin/iptables -w 3 -C OUTPUT -d 127.0.0.1/32 -p tcp --dport 15891 -m owner ! --uid-owner 0 -m comment --comment usblink-mobile-rpc -j REJECT >/dev/null 2>&1 || {
    /system/bin/iptables -w 3 -S OUTPUT >/dev/null 2>&1 || return 1
    return 0
  }
  /system/bin/iptables -w 3 -D OUTPUT -d 127.0.0.1/32 -p tcp --dport 15891 -m owner ! --uid-owner 0 -m comment --comment usblink-mobile-rpc -j REJECT
}

restore_adb() {
  [ -f "$(state_file adbd-tcp.json)" ] || [ -f "$STATE/runtime/adbd-root-owner-v3.json" ] || [ -f "$STATE/adbd-root-owner-v3.json" ] || return 0
  CLASSPATH="$MODDIR/lib/usblink-daemon.jar" /system/bin/app_process / --nice-name=usblink-restore io.usblink.mobile.Main restore-adb "$STATE" 8>&- 9>&-
}

# Only read one atomic snapshot, and confirm its author is the current living daemon.
# This path does not launch app_process or wait for the controller's operation lock.
read_status() {
  local snapshot_pid snapshot_stamp snapshot_boot snapshot_time extra json current_boot uptime ignored stop status_file daemon_pid
  stop=$(state_live stopping)
  status_file=$(state_live status.snapshot)
  daemon_pid=$(state_live daemon.pid)
  [ ! -f "$stop" ] && [ ! -f "$MODDIR/disable" ] && [ ! -f "$MODDIR/remove" ] || return 1
  [ -r "$status_file" ] || return 1
  {
    read -r snapshot_pid snapshot_stamp snapshot_boot snapshot_time extra && read -r json
  } < "$status_file" || return 1
  [ -z "$extra" ] || return 1
  case "$snapshot_pid:$snapshot_stamp:$snapshot_time" in *[!0-9:]*|:*|*::*|*:) return 1;; esac
  [ "${#snapshot_time}" -le 10 ] || return 1
  read -r current_boot < /proc/sys/kernel/random/boot_id || return 1
  [ "$current_boot" = "$snapshot_boot" ] || return 1
  read -r uptime ignored < /proc/uptime || return 1
  uptime=${uptime%%.*}
  case "$uptime" in ''|*[!0-9]*) return 1;; esac
  # Suspend counts toward expiry; a stale worker never looks like a responsive service.
  [ "$snapshot_time" -le "$uptime" ] && [ "$((uptime-snapshot_time))" -le 10 ] || return 1
  owned_record "$daemon_pid" daemon || return 1
  [ "$RECORD_PID" = "$snapshot_pid" ] && [ "$RECORD_STAMP" = "$snapshot_stamp" ] || return 1
  case "$json" in '{"ok":true,"data":{'*'}}') ;; *) return 1;; esac
  printf '%s\n' "$json"
}
