#!/bin/sh
# Package BlockDeviceGuardian (BDG) as a KernelSU/Magisk installable zip.
set -e
cd "$(dirname "$0")"
VER=$(sed -n 's/^version=//p' module.prop)
OUT="dist/BlockDeviceGuardian-${VER}.zip"
mkdir -p dist
rm -f "$OUT"
tmp=$(mktemp -d)
cp module.prop customize.sh post-fs-data.sh boot-completed.sh uninstall.sh control.sh protect.list protect.list.full supported_kmis.txt config.conf README.md LICENSE "$tmp"/
mkdir -p "$tmp/kmi"
cp kmi/*.ko "$tmp/kmi"/
chmod 0755 "$tmp"/*.sh
chmod 0644 "$tmp"/kmi/*.ko "$tmp"/module.prop "$tmp"/supported_kmis.txt "$tmp"/config.conf "$tmp"/protect.list "$tmp"/protect.list.full "$tmp"/README.md "$tmp"/LICENSE
ROOT=$(pwd)
( cd "$tmp" && zip -r -X "$ROOT/$OUT" . >/dev/null )
rm -rf "$tmp"
echo "built: $ROOT/$OUT"
unzip -l "$ROOT/$OUT"
