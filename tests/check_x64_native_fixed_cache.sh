#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
if [ "$#" -ne 0 ]; then
    echo "Usage: $0" >&2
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
    "$cc" $assoc_define -Iinclude -Isource -O2 -std=c11 -Wall -Wextra -Werror -Wpedantic \
      -mcpu=cortex-a57 -mno-outline-atomics -mgeneral-regs-only -mstrict-align \
      -D_GNU_SOURCE -include tests/x64_native_fixed_cache_config.h \
      -ffreestanding -fno-builtin -ffunction-sections -fdata-sections \
      -static -pthread -Wl,--gc-sections "$@" $common_sources -o "$output"
}
for test in regression paged prefix concurrent collisions; do
    set -- tests/x64_native_fixed_cache_arena.c
    if [ "$test" = paged ]; then
        set -- "$@" -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87
    fi
    if [ "$test" = prefix ]; then
        set -- "$@" -Wl,--wrap=skr_machine_ram_span
    fi
    if [ "$test" = collisions ]; then
        # This fixture records sync requests without changing the production API.
        set -- -Wl,--wrap=skr_aarch64_emit_machine
    fi
    build "$tmp/$test" "tests/x64_native_fixed_cache_$test.c" "$@"
    timeout 20 "$qemu" -cpu cortex-a57 "$tmp/$test"
done
build "$tmp/bounds" tests/x64_native_fixed_cache_bounds.c
timeout 20 "$qemu" -cpu cortex-a57 "$tmp/bounds"
echo "Fixed native cache regression suite PASS"
