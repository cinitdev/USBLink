#!/system/bin/sh
MODDIR=${0%/*}
if [ ! -f "$MODDIR/disable" ] && [ ! -f "$MODDIR/remove" ]; then
  . "$MODDIR/bin/common.sh"
  launch_supervisor >/dev/null
fi
