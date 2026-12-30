#!/system/bin/sh
# KernelSU/Magisk sources this during install.
if [ -z "$MODPATH" ] || [ ! -d "$MODPATH" ]; then
    abort "Invalid module path: $MODPATH"
fi
chmod -R 0755 "$MODPATH" 2>/dev/null
[ -d "$MODPATH/kmi" ] && chmod 0644 "$MODPATH"/kmi/*.ko 2>/dev/null

# The control key exists only during installation: it is printed once here
# and only its SHA-256 digest is stored in the module directory.
gen_unload_key() {
    _ts=$(date +%s%3N 2>/dev/null)
    case "$_ts" in
        [0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]) ;;
        *)
            _sec=$(date +%s 2>/dev/null)
            [ -n "$_sec" ] || _sec=0
            _ms=$(od -An -N2 -tu2 /dev/urandom 2>/dev/null | tr -d ' \n')
            [ -n "$_ms" ] || _ms=0
            _ts=$((_sec * 1000 + _ms % 1000))
            ;;
    esac
    _rand=$(od -An -N64 -tx1 /dev/urandom 2>/dev/null | tr -d ' \n' | cut -c1-64)
    [ -n "$_rand" ] || _rand=$(date +%s%N 2>/dev/null)
    printf 'sk-%s%s\n' "$_ts" "$_rand"
}

if command -v ui_print >/dev/null 2>&1; then :; else ui_print() { echo "$@"; }; fi
UNLOAD_KEY=$(gen_unload_key)
KEYHASH=$(printf '%s' "$UNLOAD_KEY" | sha256sum 2>/dev/null | cut -d' ' -f1)
[ -n "$KEYHASH" ] || KEYHASH=$(printf '%s' "$UNLOAD_KEY" | busybox sha256sum 2>/dev/null | cut -d' ' -f1)
if [ -z "$KEYHASH" ]; then
    ui_print "BlockDeviceGuardian (BDG): cannot compute key hash; aborting."
    exit 1
fi
printf '%s\n' "$KEYHASH" > "$MODPATH/key.sha256"
chmod 0600 "$MODPATH/key.sha256"
ui_print " "
ui_print "=============================================="
ui_print " BlockDeviceGuardian (BDG) pause/unload key (shown once):"
ui_print " $UNLOAD_KEY"
ui_print " Save it now. It is not stored in the module."
ui_print "=============================================="
ui_print " "

# 0.9.1: no early post-fs-data.d hook.  Remove old Aa0.sh and the old
# service.sh launcher-detection loader from previous versions.
rm -f /data/adb/post-fs-data.d/Aa0.sh 2>/dev/null
rm -f /data/adb/modules/blockguardian/service.sh 2>/dev/null
mkdir -p /data/adb/blockguardian 2>/dev/null
exit 0
