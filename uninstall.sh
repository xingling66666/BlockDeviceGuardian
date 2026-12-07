#!/system/bin/sh
# Called by KernelSU/Magisk before the module directory is removed.
# The unload key is intentionally not stored here; if the module is loaded,
# the user must run control.sh unload <key> first (or use safe mode/recovery).
if grep -q '^blockguardian ' /proc/modules 2>/dev/null; then
    echo "BlockDeviceGuardian (BDG) is rmmod-locked; run control.sh unload <key> first, or use KernelSU safe mode/recovery."
    exit 1
fi
rm -f /data/adb/post-fs-data.d/Aa0.sh
exit 0
