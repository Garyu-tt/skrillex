#!/bin/bash
# AArch64 build of the lab: the ARM64 backend against recorded hardware results.
set -e
S=/var/tmp/g15-isa
cd $S/src
F='-DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1'
make -j8 BUILD_DIR=$S/out/arm CPPFLAGS="-Iinclude -UNDEBUG $F" $S/out/arm/aarch64/libskrillex-x87-softfloat.a $S/out/arm/aarch64/libskrillex-softfloat.a >$S/out/arm.make.log 2>&1
SRC="source/usir.c source/usir_opt.c source/aarch64_emit.c source/native_code.c source/block_cache.c source/x64_lift.c source/x64_run.c source/x64_aot.c source/pe64_image.c source/elf64_image.c source/x64_interrupt.c source/x64_lapic.c source/x64_mmu.c source/machine.c source/x64_syscall.c source/x64_cpuid.c"
aarch64-linux-gnu-gcc -Iinclude -O2 -std=gnu11 -UNDEBUG $F -DSKR_X64_SYSTEM_CANONICAL_PAIR -w -static tests/x64_isa_lab.c $SRC $S/out/arm/aarch64/libskrillex-x87-softfloat.a $S/out/arm/aarch64/libskrillex-softfloat.a -lm -o $S/out/lab-arm
cd $S/out
for mode in native reference; do
  qemu-aarch64 -cpu cortex-a57 ./lab-arm legacy.tsv legacy.arm-$mode.tsv legacy.expected.bin $mode | tail -n 1
  echo "== ARM64 $mode"
  awk -F'\t' 'NR>1{v=$12; sub(/:.*/,"",v); c[v]++} END{for(k in c) print c[k], k}' legacy.arm-$mode.tsv | sort -rn
done
awk -F'\t' 'FNR==NR{a[$1]=$12; next} FNR>1 && a[$1]!=$12 {print $3,$4,$5,$8,$9,$10,"x86="a[$1],"arm="$12,$14}' legacy.results.tsv legacy.arm-native.tsv | head -n 30
