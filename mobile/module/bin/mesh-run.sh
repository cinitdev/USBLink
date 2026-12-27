#!/system/bin/sh
MODDIR=$1
[ "$MODDIR" = /data/adb/modules/usblink-mobile ] || exit 1
. "$MODDIR/bin/common.sh"
find_flock || exit 1
exec 8>"$STATE/control.flock" || exit 1
lock_control || exit 1
DAEMON_PID=$(state_live daemon.pid)
MESH_PID=$(state_live mesh.pid)
STOPPING=$(state_live stopping)
PARENT_PID=$PPID
owned_record "$DAEMON_PID" daemon || exit 1
[ "$RECORD_PID" = "$PARENT_PID" ] || exit 1
PARENT_STAMP=$RECORD_STAMP
parent_still_owned() {
  [ -d "$MODDIR" ] && [ ! -f "$MODDIR/disable" ] && [ ! -f "$MODDIR/remove" ] && [ ! -f "$STOPPING" ] || return 1
  owned_record "$DAEMON_PID" daemon || return 1
  [ "$RECORD_PID" = "$PARENT_PID" ] && [ "$RECORD_STAMP" = "$PARENT_STAMP" ]
}
parent_still_owned || exit 1
# Register before exec so a concurrent stop can identify this shell too.
write_record "$MESH_PID" $$ || exit 1
parent_still_owned || exit 1
exec 8>&-
umask 077
exec "$MODDIR/bin/usblink-net"
