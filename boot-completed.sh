#!/system/bin/sh
# BlockDeviceGuardian (BDG) 0.9.0-beta boot-completed loader.
#
# This script is executed by Magisk/KernelSU only after boot has completed.
# There is deliberately no desktop/launcher detection and no fixed sleep:
# the root manager already gates this stage, so we load and arm directly.
MODDIR=${0%/*}
[ "$MODDIR" = "$0" ] && MODDIR=.
LOG=/data/adb/blockguardian/boot.log
mkdir -p /data/adb/blockguardian 2>/dev/null

[ -x "$MODDIR/control.sh" ] || exit 0
if [ -f "$MODDIR/disable" ]; then
    echo "$(date '+%F %T') disabled=1, skip" >> "$LOG" 2>/dev/null
    exit 0
fi

echo "$(date '+%F %T') boot-completed: loading" >> "$LOG" 2>/dev/null
"$MODDIR/control.sh" load >> "$LOG" 2>&1 || exit 0
"$MODDIR/control.sh" arm >> "$LOG" 2>&1
exit 0
