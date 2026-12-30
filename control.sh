#!/system/bin/sh
# BlockDeviceGuardian (BDG) control. Root-only; intended for the module UI / adb su.
MODDIR=${0%/*}
[ "$MODDIR" = "$0" ] && MODDIR=.
export PATH=/system/bin:/system/xbin:/data/adb/ksu/bin:/data/adb/magisk:$PATH

REL=$(uname -r)
AV=$(echo "$REL" | sed -n 's/^.*-android\([0-9][0-9]*\)-.*/\1/p')
KMI="android${AV}-$(echo "$REL" | cut -d. -f1).$(echo "$REL" | cut -d. -f2)"
KO="$MODDIR/kmi/blockguardian-${KMI}-arm64.ko"
[ -f "$MODDIR/kmi/blockguardian-${REL}-${KMI}-arm64.ko" ] && KO="$MODDIR/kmi/blockguardian-${REL}-${KMI}-arm64.ko"
CONF="$MODDIR/config.conf"
PROTECT_LIST="$MODDIR/protect.list"
DISABLE_FILE="$MODDIR/disable"
MODE=strict
GRACE=0
DRY_RUN=0
STRICT_READ=1
PROTECT_ALL=1
KEYHASH=

[ -f "$CONF" ] && . "$CONF" 2>/dev/null
[ -f "$MODDIR/key.sha256" ] && KEYHASH=$(cat "$MODDIR/key.sha256" 2>/dev/null)

BB=
for candidate in /data/adb/ksu/bin/busybox /data/adb/magisk/busybox /data/adb/ap/bin/busybox; do
    if [ -x "$candidate" ]; then BB=$candidate; break; fi
done

is_loaded() {
    grep -q '^blockguardian ' /proc/modules 2>/dev/null
}

load_insmod() {
    if [ -n "$BB" ]; then "$BB" insmod "$@"; else insmod "$@"; fi
}
load_rmmod() {
    if [ -n "$BB" ]; then "$BB" rmmod "$@"; else rmmod "$@"; fi
}

file_stat() {
    if [ -n "$BB" ]; then
        "$BB" stat -Lc "$1" "$2" 2>/dev/null && return 0
    fi
    stat -Lc "$1" "$2" 2>/dev/null
}

# st_dev of the system partition, used by the kernel whitelist for real
# system executables (init/vold/ueventd/fsck).  This is the filesystem
# device number in decimal, not a block-device major:minor pair.
system_dev() {
    for _p in /system/bin/init /system /; do
        _d=$(file_stat '%d' "$_p")
        [ -n "$_d" ] || continue
        [ "$_d" != 0 ] || continue
        printf '%s\n' "$_d"
        return 0
    done
    return 1
}

# Resolve only the registered AIDL service. No process-name or PID-only fallback.
bootctl_rule() {
    _pid=$(dumpsys -t 1 --pid android.hardware.boot.IBootControl/default 2>/dev/null) || return 1
    case "$_pid" in ''|0|1|*[!0-9]*) return 1 ;; esac
    _proc="/proc/$_pid/exe"
    _exe=$(readlink "$_proc" 2>/dev/null) || return 1
    case "${_exe%/*}" in
        /vendor/bin/hw|/odm/bin/hw|/system/bin/hw|/system_ext/bin/hw) ;;
        *) return 1 ;;
    esac
    _id=$(file_stat '%d:%i' "$_proc") || return 1
    [ "$_id" = "$(file_stat '%d:%i' "$_exe")" ] || return 1
    [ "${_id%:*}" = "$(file_stat '%d' "${_exe%/*}")" ] || return 1

    # GPT queries use the parent disk, not the boot partition itself. Resolve
    # via sysfs: partition and disk can even have different major numbers.
    _slot=$(getprop ro.boot.slot_suffix 2>/dev/null)
    case "$_slot" in _a|_b) ;; *) return 1 ;; esac
    for _dir in /dev/block/by-name /dev/block/bootdevice/by-name; do
        _part=$(readlink -f "$_dir/boot$_slot" 2>/dev/null) || continue
        [ -b "$_part" ] || continue
        _sys=$(readlink -f "/sys/class/block/${_part##*/}" 2>/dev/null) || continue
        [ -f "$_sys/partition" ] || continue
        grep -qx "PARTNAME=boot$_slot" "$_sys/uevent" 2>/dev/null || continue
        _disk=$(cat "${_sys%/*}/dev" 2>/dev/null) || continue
        printf '%s:%s:%s\n' "$_pid" "$_id" "$_disk"
        return 0
    done
    return 1
}

# Build the kernel dev_t list from protect.list.  Only partitions that
# actually exist on this device are included; boot/init_boot/userdata are
# intentionally absent from the default list.
collect_protect() {
    _out=""
    [ -f "$PROTECT_LIST" ] || { echo ""; return 0; }
    _slot=$(getprop ro.boot.slot_suffix 2>/dev/null)
    while IFS= read -r _line; do
        _line=${_line%%#*}
        _line=$(printf '%s' "$_line" | tr -d ' \t\r')
        [ -n "$_line" ] || continue
        for _dir in /dev/block/by-name /dev/block/bootdevice/by-name; do
            [ -d "$_dir" ] || continue
            for _suffix in "" "$_slot" _a _b; do
                _p="$_dir/${_line}${_suffix}"
                [ -e "$_p" ] || continue
                _t=$(file_stat '%t:%T' "$_p")
                [ -n "$_t" ] || continue
                case "$_t" in 0:0) continue ;; esac
                case ",$_out," in *",$_t,"*) continue ;; esac
                if [ -n "$_out" ]; then _out="$_out,$_t"; else _out="$_t"; fi
            done
        done
    done < "$PROTECT_LIST"
    printf '%s\n' "$_out"
}



do_load() {
    if is_loaded; then
        echo "BlockDeviceGuardian (BDG) already loaded"
        return 0
    fi
    if [ -f "$DISABLE_FILE" ]; then
        echo "BlockDeviceGuardian (BDG) is disabled (OTA mode); enable it in the root manager first"
        return 1
    fi
    if [ ! -f "$KO" ]; then
        echo "No module for KMI '$KMI' (expected $KO)"
        return 1
    fi
    PROTECT_DEVS=""
    # system_dev is needed by the kernel whitelist in BOTH modes: it is how
    # init/vold/ueventd/fsck are recognised.  Without it only PID 1 matches,
    # and a denied vold open is enough to wedge the storage stack.
    SYSTEM_DEV=$(system_dev)
    if [ "$PROTECT_ALL" = "1" ]; then
        # 0.9.3: protect every block device except loop devices.  No
        # curated partition list is used, but system_dev is mandatory: with
        # every open denied, it is the ONLY thing that keeps vold/fsck
        # whitelisted.  Without it the storage stack wedges.
        if [ -z "$SYSTEM_DEV" ] || [ "$SYSTEM_DEV" = 0 ]; then
            echo "BlockDeviceGuardian (BDG): cannot determine system_dev; refusing to load (every open would be denied, including vold/fsck)"
            return 1
        fi
    else
        PROTECT_DEVS=$(collect_protect)
        if [ -z "$SYSTEM_DEV" ] || [ "$SYSTEM_DEV" = 0 ]; then
            echo "BlockDeviceGuardian (BDG): cannot determine system_dev; refusing to load (would risk boot)"
            return 1
        fi
    fi
    [ -n "$KEYHASH" ] || echo "warning: $MODDIR/key.sha256 missing; disarm and unload are locked"
    BOOTCTL=$(bootctl_rule) || BOOTCTL=
    load_insmod "$KO" mode="$MODE" grace="$GRACE" dry_run="$DRY_RUN" strict_read="$STRICT_READ" protect_all="$PROTECT_ALL" arm=0 protect="$PROTECT_DEVS" system_dev="${SYSTEM_DEV:-0}" bootctl="$BOOTCTL" keyhash="$KEYHASH"
    rc=$?
    if [ $rc -eq 0 ]; then
        if [ "$PROTECT_ALL" = "1" ]; then
            echo "BlockDeviceGuardian (BDG) loaded: mode=$MODE grace=$GRACE dry_run=$DRY_RUN strict_read=$STRICT_READ protect_all=1 (all block except loop)"
        else
            case "$PROTECT_DEVS" in
                "") _protect_count=0 ;;
                *) _protect_count=$(printf '%s\n' "$PROTECT_DEVS" | tr ',' '\n' | wc -l) ;;
            esac
            echo "BlockDeviceGuardian (BDG) loaded: mode=$MODE grace=$GRACE dry_run=$DRY_RUN strict_read=$STRICT_READ protect=$_protect_count devs"
        fi
    fi
    return $rc
}

do_arm() {
    if ! is_loaded; then
        echo "BlockDeviceGuardian (BDG) not loaded"
        return 1
    fi
    if [ -f "$DISABLE_FILE" ]; then
        echo "BlockDeviceGuardian (BDG) is disabled (OTA mode); enable it in the root manager first"
        return 1
    fi
    echo arm > /proc/blockguardian || return 1
    echo "BlockDeviceGuardian (BDG) armed"
}

case "$1" in
    boot)
        do_load && do_arm
        ;;
    boot-arm)
        # Called from /data/adb/post-fs-data.d/Aa0.sh as the earliest loader.
        do_load && do_arm
        ;;
    load)
        do_load && do_arm
        ;;
    arm)
        do_arm
        ;;
    disarm)
        if ! is_loaded; then
            echo "BlockDeviceGuardian (BDG) not loaded"
            exit 1
        fi
        KEY="$2"
        if [ $# -lt 2 ]; then
            printf 'Disarm key: ' >&2
            IFS= read -r KEY
        fi
        case "$KEY" in
            *[![:space:]]*) ;;
            *) echo "Disarm key required" >&2; exit 2 ;;
        esac
        printf 'disarm %s\n' "$KEY" > /proc/blockguardian || {
            echo "BlockDeviceGuardian (BDG) disarm failed; check the key and module status" >&2
            exit 1
        }
        echo "BlockDeviceGuardian (BDG) disarmed"
        ;;
    ota)
        KEY="$2"
        if [ -z "$KEY" ]; then
            printf 'OTA unload key: '
            read -r KEY
            [ -n "$KEY" ] || exit 2
        fi
        if is_loaded; then
            printf 'unload %s\n' "$KEY" > /proc/blockguardian || {
                echo "wrong key; BlockDeviceGuardian (BDG) remains loaded"
                exit 1
            }
            load_rmmod blockguardian
            if is_loaded; then
                echo "BlockDeviceGuardian (BDG) OTA unload failed (module still loaded)"
                exit 1
            fi
        fi
        : > "$DISABLE_FILE" || {
            echo "cannot write $DISABLE_FILE"
            exit 1
        }
        echo "BlockDeviceGuardian (BDG) OTA mode: kernel module unloaded and module disabled"
        echo "Enable it manually in the root manager to use it again."
        ;;
    unload)
        KEY="$2"
        if [ -z "$KEY" ]; then
            printf 'Unload key: '
            read -r KEY
            [ -n "$KEY" ] || exit 2
        fi
        if is_loaded; then
            printf 'unload %s\n' "$KEY" > /proc/blockguardian || {
                echo "wrong key; BlockDeviceGuardian (BDG) remains loaded"
                exit 1
            }
            load_rmmod blockguardian
            if is_loaded; then
                echo "BlockDeviceGuardian (BDG) is still loaded (rmmod failed)"
                exit 1
            fi
            echo "BlockDeviceGuardian (BDG) unloaded"
        else
            echo "BlockDeviceGuardian (BDG) not loaded"
        fi
        ;;
    detect-kmi)
        echo "REL=$REL KMI=$KMI KO=$KO"
        ;;
    status)
        if is_loaded; then
            echo "loaded: yes"
            cat /proc/blockguardian 2>/dev/null
            if [ "$PROTECT_ALL" = "1" ]; then
                echo "protect_all=1 (all block devices except loop), strict_read=$STRICT_READ"
            else
                echo "protect_list=$(collect_protect)"
                echo "system_dev=$(system_dev) strict_read=$STRICT_READ"
            fi
            [ -n "$KEYHASH" ] && echo "keyhash: set" || echo "keyhash: missing"
            [ -f "$DISABLE_FILE" ] && echo "disabled: yes (OTA)" || echo "disabled: no"
        else
            echo "loaded: no"
            [ -f "$DISABLE_FILE" ] && echo "disabled: yes (OTA)" || echo "disabled: no"
        fi
        ;;
    set)
        if is_loaded; then
            echo "BlockDeviceGuardian (BDG) is loaded; unload with the key first, or edit config.conf and reboot."
            exit 1
        fi
        shift
        for kv in "$@"; do
            case "$kv" in
                mode=*) MODE=${kv#mode=} ;;
                grace=*) GRACE=${kv#grace=} ;;
                dry_run=*) DRY_RUN=${kv#dry_run=} ;;
                strict_read=*) STRICT_READ=${kv#strict_read=} ;;
                protect_all=*) PROTECT_ALL=${kv#protect_all=} ;;
                *) echo "unknown setting: $kv"; exit 2 ;;
            esac
        done
        {
            echo "MODE=$MODE"
            echo "GRACE=$GRACE"
            echo "DRY_RUN=$DRY_RUN"
            echo "STRICT_READ=$STRICT_READ"
            echo "PROTECT_ALL=$PROTECT_ALL"
        } > "$CONF"
        echo "saved; reboot or 'control.sh reload' to apply"
        ;;
    reload)
        if is_loaded; then
            echo "BlockDeviceGuardian (BDG) is loaded; unload with the key first, then reload"
            exit 1
        fi
        do_load && do_arm
        echo "reloaded and armed"
        ;;
    *)
        echo "usage: $0 {boot|boot-arm|load|arm|disarm [key]|unload <key>|ota [key]|status|detect-kmi|set protect_all=0|1 mode=system|strict grace=SEC dry_run=0|1 strict_read=0|1|reload}"
        exit 2
        ;;
esac
