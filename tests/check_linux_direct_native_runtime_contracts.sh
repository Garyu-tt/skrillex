#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

cc=${1:-aarch64-linux-gnu-gcc}
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/skrillex-native-runtime.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

compile() {
    "$cc" -I"$repo/include" -I"$repo/source" \
        -O2 -std=c11 -Wall -Wextra -Werror -Wpedantic \
        -ffreestanding -fno-builtin -mgeneral-regs-only \
        -DSKR_LINUX_DIRECT_PROGRESS=1 \
        -DSKR_LINUX_DIRECT_CACHE_MMU=1 \
        -DSKR_LINUX_DIRECT_NATIVE=1 \
        "$@" -c "$repo/tools/exoboot/linux_direct_cache_mmu.c" \
        -o "$tmp/cache-mmu.o"
}

compile -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u

if compile -DSKR_NATIVE_CODE_BARE_METAL=1 \
        -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0600000u \
        -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u \
        >"$tmp/wrong-base.log" 2>&1; then
    echo "mismatched native arena base compiled" >&2
    exit 1
fi
grep -F "native backend and EL3 arena base diverged" \
    "$tmp/wrong-base.log" >/dev/null

if compile -DSKR_NATIVE_CODE_BARE_METAL=1 \
        -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
        -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x400000u \
        >"$tmp/wrong-size.log" 2>&1; then
    echo "mismatched native arena size compiled" >&2
    exit 1
fi
grep -F "native backend and EL3 arena size diverged" \
    "$tmp/wrong-size.log" >/dev/null

if compile >"$tmp/missing-backend.log" 2>&1; then
    echo "native runtime compiled without bare-metal backend" >&2
    exit 1
fi
grep -F "native cache/MMU runtime requires the bare-metal backend" \
    "$tmp/missing-backend.log" >/dev/null

if compile -DSKR_NATIVE_CODE_BARE_METAL=1 \
        -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u \
        >"$tmp/missing-base.log" 2>&1; then
    echo "native runtime compiled without fixed backend base" >&2
    exit 1
fi
grep -F "the native cache/MMU runtime requires a fixed backend base" \
    "$tmp/missing-base.log" >/dev/null

if compile -DSKR_NATIVE_CODE_BARE_METAL=1 \
        -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
        >"$tmp/missing-size.log" 2>&1; then
    echo "native runtime compiled without fixed backend bytes" >&2
    exit 1
fi
grep -F "the native cache/MMU runtime requires fixed backend bytes" \
    "$tmp/missing-size.log" >/dev/null

echo "Linux direct native runtime compile contracts: PASS"
