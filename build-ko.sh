#!/bin/sh
# Rebuild blockguardian.ko for a prepared GKI kernel tree.
set -e
cd "$(dirname "$0")"
KDIR=${KDIR:-/opt/ddk/kdir/android14-6.1}
SRC=${SRC:-/opt/ddk/src/android14-6.1}
TARGET_RELEASE=${TARGET_RELEASE:-6.1.166-dirty}
OUT=${OUT:-kmi/blockguardian-android14-6.1-arm64.ko}
CCWRAP="$(pwd)/tools/clang-wrap"

[ -d "$KDIR" ] || { echo "KDIR not found: $KDIR"; exit 1; }
[ -f "$KDIR/include/generated/utsrelease.h" ] || { echo "KDIR not prepared"; exit 1; }

UTS="$KDIR/include/generated/utsrelease.h"
KREL="$KDIR/include/config/kernel.release"
MK="$SRC/Makefile"
cp "$UTS" /tmp/bg-utsrelease.bak
cp "$KREL" /tmp/bg-kernel-release.bak
[ -f "$MK" ] && cp "$MK" /tmp/bg-kernel-Makefile.bak
trap 'cp /tmp/bg-utsrelease.bak "$UTS"; cp /tmp/bg-kernel-release.bak "$KREL"; [ -f /tmp/bg-kernel-Makefile.bak ] && cp /tmp/bg-kernel-Makefile.bak "$MK"' EXIT

sed -i "s/^#define UTS_RELEASE .*/#define UTS_RELEASE \"$TARGET_RELEASE\"/" "$UTS"
printf '%s\n' "$TARGET_RELEASE" > "$KREL"
if [ -f "$MK" ]; then
    sed -i 's/^KBUILD_CFLAGS   += -fconserve-stack/# fconserve-stack disabled for clang 22 external module build/' "$MK"
fi

rm -f src/blockguardian.ko src/blockguardian.o src/blockguardian.mod.o src/blockguardian.mod src/blockguardian.mod.c src/Module.symvers src/modules.order
make -C "$KDIR" M="$(pwd)/src" ARCH=arm64 \
    CC="$CCWRAP" LD=ld.lld NM=llvm-nm OBJCOPY=llvm-objcopy OBJDUMP=llvm-objdump READELF=llvm-readelf \
    KCFLAGS=-fsanitize=kcfi CONFIG_DEBUG_INFO_BTF_MODULES= modules
mkdir -p "$(dirname "$OUT")"
cp src/blockguardian.ko "$OUT"
llvm-strip --strip-debug "$OUT" 2>/dev/null || true
echo "built: $OUT"
