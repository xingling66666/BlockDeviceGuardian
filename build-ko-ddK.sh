#!/bin/sh
# Build one BlockDeviceGuardian (BDG) KO inside a DDK container.
set -eu

KDIR=${KDIR:-${KERNEL_SRC:-}}
if [ -z "$KDIR" ]; then
    echo "KDIR/KERNEL_SRC is not set" >&2
    exit 1
fi

KMI=${KMI:-unknown}
cd "$(dirname "$0")"

rm -f src/blockguardian.ko src/blockguardian.o src/blockguardian.mod.o \
      src/blockguardian.mod src/blockguardian.mod.c src/Module.symvers src/modules.order

make -C "$KDIR" M="$PWD/src" ARCH=arm64 LLVM=1 CONFIG_DEBUG_INFO_BTF_MODULES= modules

OUT=${OUT:-out/blockguardian-${KMI}-arm64.ko}
mkdir -p "$(dirname "$OUT")"
cp src/blockguardian.ko "$OUT"
if command -v llvm-strip >/dev/null 2>&1; then
    llvm-strip -d "$OUT" 2>/dev/null || true
fi
echo "built: $OUT"
