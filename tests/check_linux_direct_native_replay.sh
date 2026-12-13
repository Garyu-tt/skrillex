#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit opt-in pinned replay; the kernel is not redistributed.
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: sh tests/check_linux_direct_native_replay.sh KERNEL INITRAMFS REPORT" >&2
    exit 2
fi
# Preserve trailing newlines in pathnames: command substitution normally strips them.
# Each path command emits one newline; append a sentinel, then remove both.
path_output() { "$@" && printf '.'; }
kernel=$(path_output realpath -- "$1")
kernel=${kernel%??}
initramfs=$(path_output realpath -- "$2")
initramfs=${initramfs%??}
case "$3" in
    ''|*/) echo "Report must name a file" >&2; exit 2;;
esac
# Resolve the parent, not the final component: even a dangling symlink
# at the requested output is an existing destination and must be refused.
parent=$(path_output dirname -- "$3")
parent=${parent%??}
parent=$(path_output realpath -m -- "$parent")
parent=${parent%??}
name=$(path_output basename -- "$3")
name=${name%??}
report=$parent/$name
if [ -e "$report" ] || [ -L "$report" ]; then
    echo "Refusing to replace existing report: $report" >&2
    exit 2
fi
check_sha() {
    # Do not let a successful cut hide a failing digest command in POSIX sh.
    actual=$(sha256sum < "$1") || {
        echo "Unable to hash: $1" >&2
        exit 3
    }
    actual=${actual%% *}
    if [ "$actual" != "$2" ]; then
        echo "SHA256 mismatch: $1" >&2
        exit 3
    fi
}
check_sha "$kernel" d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861
check_sha "$initramfs" 1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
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
test "$(wc -c < "$tmp/report.bin")" -eq 348
check_sha "$tmp/report.bin" 464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2
# Only a verified report is published. A hard link fails if destination exists;
# copy to a temporary file in that filesystem first.
out_tmp=$(mktemp "$parent/.native-report.XXXXXX")
trap 'rm -rf "$tmp"; rm -f "$out_tmp"' EXIT
cp "$tmp/report.bin" "$out_tmp"
# -T prevents a directory appearing after the initial check from being
# treated as a destination directory rather than the exact output pathname.
ln -T -- "$out_tmp" "$report"
echo "PASS: pinned native AArch64 replay (hosted, not Tegra EL3)"
sha256sum "$report"
