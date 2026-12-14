#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
if [ "$#" -ne 0 ] && [ "$#" -ne 2 ]; then
    echo "Usage: $0 [pinned-kernel pinned-initramfs]" >&2
    exit 2
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
ulimit -c 0
cc=${CROSS_CC:-aarch64-linux-gnu-gcc}
qemu=${QEMU_AARCH64:-qemu-aarch64}
assoc_define=
case ${FIXED_CACHE_ASSOC:-0} in
    0) ;;
    1) assoc_define=-DSKR_X64_FIXED_CACHE_2WAY=1 ;;
    *) echo "FIXED_CACHE_ASSOC must be 0 or 1" >&2; exit 2 ;;
esac
common_sources="source/usir.c source/block_cache.c source/x64_lift.c source/x64_run.c
source/machine.c source/x64_mmu.c source/x64_lapic.c source/x64_interrupt.c
source/x64_syscall.c source/x64_cpuid.c source/aarch64_emit.c source/native_code.c"

build() {
    output=$1
    shift
    # shellcheck disable=SC2086
    "$cc" -Iinclude -Isource -O2 -std=c11 -Wall -Wextra -Werror -Wpedantic \
      -D_GNU_SOURCE $assoc_define -include tests/x64_native_fixed_cache_config.h \
      -ffreestanding -fno-builtin -ffunction-sections -fdata-sections \
      -static -pthread -Wl,--gc-sections "$@" $common_sources -o "$output"
}
for test in regression paged concurrent; do
    build "$tmp/$test" "tests/x64_native_fixed_cache_$test.c" \
        tests/x64_native_fixed_cache_arena.c
    timeout 20 "$qemu" "$tmp/$test"
done
build "$tmp/bounds" tests/x64_native_fixed_cache_bounds.c
timeout 20 "$qemu" "$tmp/bounds"

# Check command exit status before parsing its output; a successful cut or
# test must never hide failure of an evidence producer.
verify_sha256() {
    checksum=$(sha256sum < "$1") || return 1
    actual=${checksum%% *}
    test "$actual" = "$2"
}
if [ "$#" -eq 2 ]; then
    verify_sha256 "$1" \
      d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861
    verify_sha256 "$2" \
      1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40
    build "$tmp/replay" -DSKR_LINUX_DIRECT_NATIVE=1 -DSKR_LINUX_DIRECT_STACK_AUDIT=1 \
        -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc \
        tools/linux/linux_direct_elf4_verify.c tests/x64_native_fixed_cache_arena.c \
        source/linux_direct.c source/linux_direct_runtime_abi.c source/linux_bzimage.c
    timeout "${REPLAY_TIMEOUT:-120}" "$qemu" "$tmp/replay" "$1" "$2" "$tmp/report.bin"
    report_size=$(wc -c < "$tmp/report.bin")
    test "$report_size" -eq 348
    verify_sha256 "$tmp/report.bin" \
      464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2
    echo "Pinned hosted Native fixed cache replay PASS (not Tegra qualification)"
fi
echo "Fixed native cache regression suite PASS"
