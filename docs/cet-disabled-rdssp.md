# RDSSPD/RDSSPQ in the CET-disabled profile

## Result and architectural contract

Skrillex now accepts the ordinary register encodings of `RDSSPD` and `RDSSPQ`
as a no-operation in its existing CET-disabled x86-64 profile. This preserves
the entire destination register, all flags and defined-flag metadata. In
particular, the nominal 32-bit form must not zero the upper half of the
destination when shadow stacks are disabled.

The [Intel SDM, RDSSPD/RDSSPQ, Vol. 2B 4-548/4-549](https://cdrdv2-public.intel.com/782156/325383-sdm-vol-2abcd.pdf#page=1282)
specifies no operation when shadow stacks are disabled or CET is unsupported.
Its operation assigns a destination only when CR4.CET and the relevant
supervisor/user shadow-stack enable are both active; it changes no flags.
The [later combined SDM, Vol. 2B 4-558](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1843)
provides the same contract.

This is compatible with the implemented machine contract: guest CPUID leaf 7
returns zero, including CET shadow-stack and IBT feature bits, and loading
CR4.CET is refused without changing the MMU configuration. Both the normal
and diagnostic OS-XMM profiles are tested. This change does not add enabled
CET, shadow-stack memory, CET MSRs or a CPUID feature claim. If a future
profile enables CET, it must implement the conditional active semantics and
update this guard test before accepting that configuration.

The decoder accepts a leading mandatory `F3`, an optional single REX prefix,
`0F 1E`, and register ModRM `/1` (`C8` through `CF`). The REX.W distinction
selects the nominal 32/64-bit form; REX.B chooses the register bank, while
REX.R/X do not affect this instruction. All 136 encodings in that scope use
the existing `X64_NOP` translation. No memory operand or nominal SSP is read.
The existing exact `ENDBR64` compatibility path is unchanged. Additional
legacy prefix combinations remain unimplemented; refusing one does not
assert that every such encoding is architecturally invalid.

## Original Ubuntu loader witness

The unchanged initrd contains `usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2`,
SHA256 `cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81`.
Its file/virtual offset `0x26051` contains these original 14 bytes:

```asm
xor eax, eax              # 31 c0
rdsspq rax                # f3 48 0f 1e c8
mov [rdi + 0x58], rax     # 48 89 47 58
xor eax, eax              # 31 c0
ret                      # c3
```

The narrow witness executes those exact bytes with ordinary paged guest code,
data and a return address. On the unchanged base
`669e8794244d4a866494cceac4586bd5105a9c0b` it retires the first XOR, stops on
F3 and leaves the saved-SSP destination sentinel untouched. With the decoder
change it retires all five instructions, stores the zero prepared by the
first XOR, returns to the expected guest PC, and preserves unrelated data,
registers and flag semantics. No guest library, kernel or initrd was patched.

The first redacted full-run F3 stop made this fragment a candidate. The
separate frozen `669e879` full Ubuntu run then stopped naturally at
2026-12-18T15:44:57Z with RIP `0x79336cf8b053` and 1,862,758,333 retired
instructions. Its complete 15-byte executable fingerprint at that RIP is
`6b142b614537986bd4f20fe9315d35d817164d36a554d806c9cfb9cd31d4b358`.
That is an exact match to the original loader's window at `0x26053`, unique
among 2241 matching-page-offset executable windows in 45 original initrd ELF
files. No debugger mapping or secret register/seed dump was used. The full
logs, search script, inventory and explicit search limits are in
[the completed fingerprint packet](evidence/p1-stock-code-fingerprint-20261218/README.md).

## Qualification and reproduction

Run the dedicated default host regression with:

```sh
make -j2 build/x64-cet-disabled CFLAGS='-O2 -g'
build/x64-cet-disabled
build/x64-cet-disabled --stock-witness
```

For Cortex-A57 code generation and native AArch64 execution under QEMU:

```sh
make -j2 build/aarch64/x64-cet-disabled \
  CFLAGS='-O2 -mcpu=cortex-a57 -mno-outline-atomics'
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-cet-disabled
```

The tests cover all 136 encodings, 544 CPL/flag combinations per execution
mode, whole-register preservation, public USIR translation, every truncated
prefix of accepted encodings, 15 refused variants, ENDBR64 compatibility and
the exact loader tail. A noncanonical RSP and unbacked data mappings ensure
the no-operation performs no operand access. CPUID and CR4 checks guard the
profile assumption. The ARM64 run passes both the reference and native
translation modes. The diagnostic profile passes with AddressSanitizer and
UndefinedBehaviorSanitizer; leak checking is excluded from that receipt.

A separate native x86-64 oracle also passes 136 real-instruction cases with
sentinel values and flag patterns on a host where a preliminary RDSSPQ probe
confirmed shadow stacks were inactive. It does not change host CET state.
Related existing x64-lift and x64-system-cpuid regressions pass. Independent
source/ISA review found no blocking issue.

Exact commands, outputs, source and binary identities, original byte window,
initial fixture API correction, unsuccessful detached WSL launch receipt and
independent review are in
[the evidence directory](evidence/p1-cet-rdssp-20261218/README.md).

## Next actions

1. Follow the [new f393 full run](evidence/p1-stock-rdssp-capture-20261218/README.md),
   started at 15:47:02Z with this qualified fix, the unchanged stock inputs,
   a fresh mutable disk and frame receiver. Do not restart the completed 669
   run or replace its frozen binary.
2. Record the next actual stop or frame progress with the same fingerprint
   and input-identity controls; retain all rollback artifacts.
3. Keep following userspace, graphical-target and actual frame progress.
   This narrow fix and its loader witness do not establish KDE boot or
   hardware acceleration.
