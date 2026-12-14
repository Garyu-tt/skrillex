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

# Each successful configuration must create its own object, not reuse a
# previous compile's output or report success without writing anything.
compile_positive() {
    rm -f "$tmp/cache-mmu.o"
    compile "$@"
    if [ ! -f "$tmp/cache-mmu.o" ] || [ -L "$tmp/cache-mmu.o" ] || [ ! -s "$tmp/cache-mmu.o" ]; then
        echo "native runtime compiler did not create a nonempty regular object" >&2
        exit 1
    fi
}

compile_positive -DSKR_NATIVE_CODE_BARE_METAL=1 \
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

# A non-native cache/MMU build must not require the Profile 15 backend.
compile_positive -USKR_LINUX_DIRECT_NATIVE

expect_refusal() {
    label=$1
    diagnostic=$2
    shift 2
    if compile "$@" >"$tmp/$label.log" 2>&1; then
        echo "$label unexpectedly compiled" >&2
        exit 1
    fi
    grep -F "$diagnostic" "$tmp/$label.log" >/dev/null
}

expect_refusal missing-base "native cache/MMU runtime requires a fixed backend base" \
    -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u
expect_refusal missing-size "native cache/MMU runtime requires fixed backend bytes" \
    -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u
expect_refusal missing-progress "cache/MMU experiment requires the diagnostic progress journal" \
    -USKR_LINUX_DIRECT_PROGRESS -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u
expect_refusal missing-cache-mmu "linux_direct_cache_mmu.c is only for the isolated cache/MMU runtime" \
    -USKR_LINUX_DIRECT_CACHE_MMU -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u

echo "Linux direct native runtime compile contracts: PASS"
