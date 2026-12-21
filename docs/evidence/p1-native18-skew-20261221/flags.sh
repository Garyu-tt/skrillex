# SPDX-License-Identifier: GPL-3.0-or-later
# Sourced by verify.sh. GCC builds a single unit at a time.
cross=aarch64-linux-gnu-gcc
common=(-O2 -std=c11 -Wall -Wextra -Wpedantic -Werror -UNDEBUG
    -D_GNU_SOURCE -include tests/x64_native_fixed_cache_config.h
    -ffunction-sections -fdata-sections -ffreestanding -fno-builtin
    -DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_FIXED_CACHE_2WAY=1
    -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1
    -DSKR_DIAGNOSTIC_FIXED_CACHE=1 -DSKR_X64_SYSTEM_CANONICAL_PAIR
    -Iinclude -Isource -Itests)
arch=(-mcpu=cortex-a57 -mno-outline-atomics -mgeneral-regs-only -mstrict-align)
skew=(-DSKR_X64_FIXED_CACHE_SKEW_REVERSE=1)
units=(usir block_cache x64_lift machine x64_mmu x64_lapic x64_interrupt x64_syscall
       x64_cpuid aarch64_emit native_code)
