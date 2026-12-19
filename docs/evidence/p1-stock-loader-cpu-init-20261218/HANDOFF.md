# Original Ubuntu loader CPU initialization witness

The hosted `ac46e6b` full guest reached stock `/init`, but original libc refused
the CPU ISA and PID 1 exited 127. Its diagnostic CPUID.1 EDX was `0x0780a171`,
including every x86-64 baseline bit. The previous classifier-only test supplied
usable features directly and therefore did not cover this failure.

## Exact executable cause

This witness uses the same original Ubuntu GLIBC 2.39-0ubuntu8.8 loader,
SHA256 `cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81`.
It preserves 2743 instruction bytes in ten spans, with original virtual
addresses and relative displacements. The original source explains the same
behavior: glibc 2.39 `sysdeps/x86/cpu-features.c` reads leaf 1 inside the
non-null `family` branch of `get_common_indices`; the unknown-vendor call
passes a null family pointer. See
https://github.com/bminor/glibc/blob/glibc-2.39/sysdeps/x86/cpu-features.c.

Execution starts at original VA `0x195e0`, runs the original CPUID.0 at
`0x19616`, follows original vendor branches and raw/active feature setup,
then stops at `0x190ca` immediately after the original ISA-level store.
The recognized Intel path reaches `0x1a3f8` and calls the original common
reader at `0x18400`; its leaf-1 query at `0x18415` populates raw EDX at
`0x37b30`. The unknown path reaches `0x19642` and starts its inlined common
queries with leaf 7, omitting leaf 1. `update_active` at `0x18ef0` consumes
that raw state before the original classifier writes `0x37c68`.

Fresh raw/active feature storage is zero, as verified in the original ELF.
The test does not seed a feature bit or ISA level. The guest runs at CPL3
with checked paging, a GDT and a mapped LAPIC; each instruction is original,
and every step must retire exactly one instruction without MMIO, interrupt
or exception. The original libc property branch then checks the computed
level against its actual `GNU_PROPERTY_X86_ISA_1_NEEDED = 1`.

## Causal controls and admission

Three cases run in each available execution mode: production CPUID identity,
and two test-only controls which replace only CPUID.0's three vendor-return
registers after that instruction executes. Later CPUID queries and all feature
bits remain those of the production implementation. Code bytes never change.

| Diagnostic identity | Original query sequence | Raw EDX | Active EDX | ISA level | Instructions |
|---|---|---|---|---:|---:|
| SkrillexCPU! | 0, 7:0, 7:1 | 0 | 0 | 0, rejects | 148 |
| GenuineIntel | 0, 1, 7:0, 7:1, 80000000, 80000001, 80000007, 80000008 | 0780a171 | 07808110 | 1, accepts | 214 |

The permanent diagnostic admission assertion requires the actual production
identity to pass this complete path. Old `5717d38` correctly fails that gate.
Root's committed CPUID fix `542bfa2`, source SHA256
`9835412f271a2653180c58ea172305579ac48278620c4f6620c117b2cec7ed69`, passes.
It was substituted as one byte-preserved translation unit for validation and
then verified byte-for-byte against the committed source. This lane introduces
no additional change to `source/x64_cpuid.c`. Default feature flags still
yield ISA level zero even in the Intel vendor control, proving the test does
not invent a usable baseline. Before/after receipts are retained alongside
this document; complete build logs stay in the local evidence directory below.

Host reference execution passed. The host cannot execute generated AArch64,
so no native/physical result is claimed here. The test automatically runs
reference and native modes when native execution is available.

## Reproduce and continue

Apply root's experimental CPUID compatibility fix before the new probe gate.
Then build/run `build/x64-stock-cpu-init` and `build/x64-stock-cpu-init-probe`.
Equivalent `build/aarch64/` targets depend explicitly on both numerical
libraries and are registered in the normal test lists. Fixture verification:

```sh
python3 docs/evidence/p1-stock-loader-cpu-init-20261218/verify_fixture.py
```

Pass `--original-loader /path/to/ld-linux-x86-64.so.2` to additionally verify
the full original ELF hash, every span and the initial zero ranges. Only the
CPU initializer through its first classifier result and the property branch
are executed: tunables, later model preferences and the complete loader/guest
remain outside this focused witness. This is a gate for the next stock boot,
not evidence that KDE or all advertised CPU behavior is complete.

Local full logs and original ELF:
`/workspace/scratch/2c4a84bc3181/stock-loader-cpu-init-20261218`.
No additional whole-guest boot was started while building this witness.
