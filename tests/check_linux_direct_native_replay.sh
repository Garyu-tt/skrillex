#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit opt-in pinned replay; the kernel is not redistributed.
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: sh tests/check_linux_direct_native_replay.sh KERNEL INITRAMFS REPORT" >&2
    exit 2
fi
# A sentinel preserves trailing newlines in realpath output through command
# substitution. Remove the delimiter newline and sentinel, not pathname bytes.
kernel=$(realpath -- "$1" && printf x)
kernel=${kernel%??}
initramfs=$(realpath -- "$2" && printf x)
initramfs=${initramfs%??}
# Canonicalize the parent only: resolving the final name would follow a
# dangling symlink and publish to its target instead of refusing the path.
report_name=${3##*/}
if [ -z "$report_name" ]; then
    echo "Report must name a file: $3" >&2
    exit 2
fi
case "$3" in
    */*) report_parent=${3%/*}; report_parent=${report_parent:-/};;
    *) report_parent=.;;
esac
report_dir=$(realpath -m -- "$report_parent" && printf x)
report_dir=${report_dir%??}
report="${report_dir%/}/$report_name"
if [ -e "$report" ] || [ -L "$report" ]; then
    echo "Refusing to replace existing report: $report" >&2
    exit 2
fi
require_regular_file() {
    if [ ! -f "$1" ] || [ -L "$1" ]; then
        echo "Expected regular file: $1" >&2
        exit 3
    fi
}
check_sha() {
    require_regular_file "$1"
    # Read the bytes via stdin: GNU sha256sum escapes some filenames in its output.
    actual=$(sha256sum < "$1")
    actual=${actual%% *}
    if [ "$actual" != "$2" ]; then
        echo "SHA256 mismatch: $1" >&2
        exit 3
    fi
}
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
# Verify private snapshots, then give the verifier those same paths. The
# caller may otherwise change an input while the compiler is running.
require_regular_file "$kernel"
require_regular_file "$initramfs"
# GNU dd opens the source without following a replacement symlink or
# blocking on a FIFO substituted after the regular-file check. The private
# snapshot still has to match the pinned digest before use.
dd if="$kernel" of="$tmp/kernel" iflag=nofollow,nonblock status=none
dd if="$initramfs" of="$tmp/initramfs" iflag=nofollow,nonblock status=none
kernel="$tmp/kernel"
initramfs="$tmp/initramfs"
check_sha "$kernel" d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861
check_sha "$initramfs" 1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40
"${CROSS_CC:-aarch64-linux-gnu-gcc}" -Iinclude -O2 -std=c11 -Wall -Wextra -Werror \
    -D_GNU_SOURCE -include tests/x64_native_borrowed_config.h \
    -DSKR_LINUX_DIRECT_NATIVE=1 -ffreestanding -fno-builtin \
    -ffunction-sections -fdata-sections -static -Wl,--gc-sections \
    tools/linux/linux_direct_elf4_verify.c tests/linux_direct_native_replay_arena.c \
    source/linux_direct.c source/linux_direct_runtime_abi.c source/linux_bzimage.c \
    source/usir.c source/block_cache.c source/x64_lift.c source/x64_run.c \
    source/machine.c source/x64_mmu.c source/x64_lapic.c source/x64_interrupt.c \
    source/x64_syscall.c source/x64_cpuid.c source/aarch64_emit.c source/native_code.c \
    -o "$tmp/native-replay"
timeout "${REPLAY_TIMEOUT:-120}" "${QEMU_AARCH64:-qemu-aarch64}" \
    "$tmp/native-replay" "$kernel" "$initramfs" "$tmp/report.bin"
require_regular_file "$tmp/report.bin"
test "$(wc -c < "$tmp/report.bin")" -eq 348
check_sha "$tmp/report.bin" 464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2
# Only a verified report is published. A hard link fails if destination exists;
# copy to a temporary file in that filesystem first.
out_tmp=$(mktemp "${report_dir%/}/.native-report.XXXXXX")
trap 'rm -rf "$tmp"; rm -f "$out_tmp"' EXIT
cp "$tmp/report.bin" "$out_tmp"
# Verify the actual staged bytes, not merely the source of the copy.
check_sha "$out_tmp" 464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2
ln -T -- "$out_tmp" "$report"
# Refuse a mismatching digest even after publication; do not remove a path
# that another process may have replaced.
check_sha "$report" 464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2
printf '%s  -\n' "$actual"
echo "PASS: pinned native AArch64 replay (hosted, not Tegra EL3)"
