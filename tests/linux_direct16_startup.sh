#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Object checks only. Never supply a stand-in lease or create a boot image.
set -eu
out=$1 cc=$2 nm=$3
src=tools/exoboot
set -- -mcpu=cortex-a57 -ffreestanding -mgeneral-regs-only -mstrict-align \
    -O2 -Wall -Wextra -Werror -Iinclude -Isource \
    -DSKR_LINUX_DIRECT_PROGRESS=1 -DSKR_LINUX_DIRECT_CACHE_MMU=1 \
    -DSKR_X64_NATIVE_FIXED_CACHE=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES

if "$cc" "$@" -DSKR_LINUX_DIRECT16_VIRT=1 -fsyntax-only \
    "$src/linux_direct_cache_mmu.c" 2>"$out/ld16-mismatch.log"; then
    echo "virt compiled without ABI2" >&2
    exit 1
fi
grep -q 'requires explicit ABI2' "$out/ld16-mismatch.log"
set -- "$@" -DSKR_LINUX_DIRECT16_ABI2=1
"$cc" "$@" -c "$src/linux_direct_runtime.S" -o "$out/ld16-entry.o"
"$cc" "$@" -DSKR_LINUX_DIRECT16_VIRT=1 -c "$src/linux_direct_runtime.S" -o "$out/ld16-virt-entry.o"
cmp "$out/ld16-entry.o" "$out/ld16-virt-entry.o"
"$nm" -a "$out/ld16-entry.o" >"$out/ld16-entry.nm"
grep -E '^0+80 a REPORT_WORDS$' "$out/ld16-entry.nm"
grep -E '^0+150 a RUNTIME_STATE_WORD$' "$out/ld16-entry.nm"
grep -E '^0+170 a STOP_WORD$' "$out/ld16-entry.nm"

"$cc" "$@" -c "$src/linux_direct_cache_mmu.c" -o "$out/ld16-mmu.o"
"$nm" "$out/ld16-mmu.o" >"$out/ld16-mmu.nm"
grep -E ' T skr_linux_direct16_mmu_enable$' "$out/ld16-mmu.nm"
# A strong undefined symbol is mandatory. A weak fallback would grant a
# path to deployment without the independent platform ownership check.
grep -E ' U skr_linux_direct16_platform_owns$' "$out/ld16-mmu.nm"
