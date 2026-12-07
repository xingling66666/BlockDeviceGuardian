#!/system/bin/sh
# 0.9.0-beta: this script intentionally does nothing except clean up legacy
# loaders from older versions.  The guard MUST NOT load during boot.
MODDIR=${0%/*}
[ "$MODDIR" = "$0" ] && MODDIR=.
rm -f /data/adb/post-fs-data.d/Aa0.sh 2>/dev/null
rm -f "$MODDIR/service.sh" 2>/dev/null
exit 0
