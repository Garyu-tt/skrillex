#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
src=$(realpath "$1")
out=$2
mkdir "$out"
out=$(realpath "$out")
export TMPDIR="$out"
for cc in gcc clang aarch64-linux-gnu-gcc
do
    mkdir "$out/$cc"
    (
        cd "$out/$cc"
        # X64_TEST from the fixed source tree.
        set --
        for unit in usir usir_opt aarch64_emit native_code block_cache x64_lift x64_run \
                    x64_aot pe64_image elf64_image x64_interrupt x64_lapic x64_mmu machine \
                    x64_syscall x64_cpuid
        do
            set -- "$@" "$src/source/$unit.c"
        done
        nice -n18 "$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic \
            -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM \
            -I"$src/include" -c "$@"
        echo "$cc objects ready"
    )
done
