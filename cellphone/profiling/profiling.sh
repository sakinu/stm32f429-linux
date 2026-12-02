#!/bin/sh
# Usage: cellphone/profiling/profiling.sh apply|remove
# Adds/removes the lvglsim/lvgl instrumentation in the lv_port_linux working tree.
# Run "make cellphone-rebuild rootfs-ext2" afterwards; after a full
# "make cellphone" (fresh clone) run "apply" again.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CELL=$HERE/..
BR=$CELL/../buildroot-2026.02/output/host
PORT=$CELL/lv_port_linux
BIN=$CELL/build/bin/lvstart

# Refuse before touching anything: patch(1) would otherwise half-apply.
check() {
    grep -q "$1" "$PORT/src/main.c" && state=applied || state=clean
    if [ "$state" != "$2" ]; then echo "profiling: tree is already $state" >&2; exit 1; fi
}

case "$1" in
apply)
    check BOOT_PHASE clean
    patch -p1 --dry-run -s -d "$PORT" < "$HERE/frame-timing.patch"
    patch -p1 -d "$PORT" < "$HERE/frame-timing.patch"
    patch -p1 -d "$PORT" < "$HERE/boot-timing.patch"
    patch -p1 -d "$PORT" < "$HERE/mem-snapshot.patch"
    mkdir -p "$CELL/build/bin"
    "$BR/bin/arm-linux-gcc" -O2 -mcpu=cortex-m4 -mthumb -mfdpic \
        --sysroot="$BR/arm-buildroot-uclinuxfdpiceabi/sysroot" "$HERE/lvstart.c" -o "$BIN"
    "$BR/bin/arm-linux-strip" "$BIN"
    ;;
remove)
    check BOOT_PHASE applied
    patch -R -p1 --dry-run -s -d "$PORT" < "$HERE/mem-snapshot.patch"
    patch -R -p1 -d "$PORT" < "$HERE/mem-snapshot.patch"
    patch -R -p1 -d "$PORT" < "$HERE/boot-timing.patch"
    patch -R -p1 -d "$PORT" < "$HERE/frame-timing.patch"
    rm -f "$BIN"
    ;;
*)  sed -n '2,5p' "$0" >&2; exit 2 ;;
esac
