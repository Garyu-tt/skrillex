#!/bin/bash
# Rebuild corpus-independent lab binary and probe the legacy space.
set -e
cd /var/tmp/g15-isa/src
SRC="source/usir.c source/usir_opt.c source/aarch64_emit.c source/native_code.c source/block_cache.c source/x64_lift.c source/x64_run.c source/x64_aot.c source/pe64_image.c source/elf64_image.c source/x64_interrupt.c source/x64_lapic.c source/x64_mmu.c source/machine.c source/x64_syscall.c source/x64_cpuid.c"
FLAGS="-Iinclude -O2 -std=gnu11 -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1 -DSKR_X64_SYSTEM_CANONICAL_PAIR -w"
cc $FLAGS tests/x64_isa_lab.c $SRC ../out/host/libskrillex-x87-softfloat.a ../out/host/libskrillex-softfloat.a -lm -o ../out/lab
cd ../out
./lab legacy.tsv legacy.results.tsv legacy.expected.bin
awk -F'\t' 'NR>1{v=$12; sub(/:.*/,"",v); print $14=="" ? v : v}' legacy.results.tsv | sort | uniq -c
awk -F'\t' '$12 ~ /mismatch|refused|crash/{print $3,$4,$5,$8,$9,$10,$11,$12,$13,$14}' legacy.results.tsv | head -n ${1:-40}
