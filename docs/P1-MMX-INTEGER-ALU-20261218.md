# Diagnostic MMX packed integer arithmetic and logic

## Result and scope

The diagnostic CPU profile now executes eighteen original MMX arithmetic and
logical operations with register or 64-bit RAM operands. The implementation is
qualified against real AMD64 arithmetic, the guest reference executor and the
AArch64 native execution path under `qemu-aarch64`. It remains behind
`SKR_DIAGNOSTIC_TRACK_OS_XMM`. CPUID.MMX, FXSR, SSE and SSE2 are not promoted.

This is one completed family within an incomplete MMX implementation. Packing,
unpacking, comparison, multiply and shifts remain separate work. Qword add and
subtract and later MMX extensions are outside this change. This record makes
no guest SMP, complete x87/SSE, boot acceptance or physical Switch claim.

## Qualified operations

Each encoding below has no mandatory `66`, `F2` or `F3` prefix and uses
`0F opcode /r`. The destination is one of the eight physical MMX registers;
the source is another MMX register or eight bytes of RAM.

| Family | Instructions | Opcode bytes | Result |
| --- | --- | --- | --- |
| Wrapping addition | PADDB, PADDW, PADDD | FC, FD, FE | Low 8, 16 or 32 bits of each sum |
| Wrapping subtraction | PSUBB, PSUBW, PSUBD | F8, F9, FA | Low 8, 16 or 32 bits of each difference |
| Signed saturating addition | PADDSB, PADDSW | EC, ED | Clamp to signed byte or word range |
| Signed saturating subtraction | PSUBSB, PSUBSW | E8, E9 | Clamp to signed byte or word range |
| Unsigned saturating addition | PADDUSB, PADDUSW | DC, DD | Clamp to FF or FFFF |
| Unsigned saturating subtraction | PSUBUSB, PSUBUSW | D8, D9 | Clamp negative results to zero |
| Logic | PAND, PANDN, POR, PXOR | DB, DF, EB, EF | AND, complement-destination AND source, OR, XOR |

The side-effect-free helper uses explicitly bounded unsigned and `int64_t`
arithmetic. Signed saturation does not depend on signed overflow or narrowing
an out-of-range value to a signed byte/word. PANDN complements the old
destination. Both operands are captured before updating the destination, so
source/destination aliases have the same behavior as different registers.

These operations preserve RFLAGS and the GPRs. The executor uses the existing
shared physical x87/MMX bank: a successful destination write sets its upper
16 bits to FFFF, sets all tags to occupied and resets TOP to zero. Other
physical register payloads, XMM registers and MXCSR remain unchanged. The
state protocol is shared with the separately qualified MMX transfer lane.

Intel's primary descriptions specify the saturation and bitwise behavior:
[PADDSB/PADDSW](https://intel.github.io/SDM/instruction/PADDSB-PADDSW.html),
[PADDUSB/PADDUSW](https://intel.github.io/SDM/instruction/PADDUSB-PADDUSW.html),
[PAND](https://intel.github.io/SDM/instruction/PAND.html) and
[PANDN](https://intel.github.io/SDM/instruction/PANDN.html).
The [Intel SDM](https://cdrdv2-public.intel.com/825743/325462-sdm-vol-1-2abcd-3abcd-4.pdf)
defines the MMX/x87 alias state and exception rules. Native state checks and
the independent priority probe below test the implemented contract directly.

## Prefixes, memory and exceptions

The register matrix covers all eight destinations, all eight sources and no
REX plus every REX byte from 40 through 4F for all eighteen instructions.
REX.R and register-form REX.B do not create MM8–MM15. REX.W is ignored for
these fixed-width MMX operations. REX.B/X retain their usual role in memory
addressing. The memory matrix includes SIB, RIP-relative, FS and GS addressing,
unaligned reads and reads across a page boundary.

The existing MMX control gate checks CR0.EM, CR0.TS and pending unmasked x87
exceptions before reading an operand. Qualified priority is #UD, then #NM,
then #MF. CR4.OSFXSR is not required for MMX. A split read stages the complete
eight-byte operand before changing the MMX destination, tags or TOP. The
staged accessed-bit overlay is visible when the operand aliases its own page
table. No write permission or dirty bit is required for a read.

The profile continues to refuse address-size override, LOCK, F2/F3 and other
unqualified prefix combinations. FS/GS register forms are also outside this
decoder subset. In particular, LOCK refusal is not claimed to be a complete
architectural #UD dispatcher. `66` forms keep their XMM meanings or remain
unsupported; they cannot enter the new MMX executor. Noncanonical addresses,
MMIO and absent physical RAM retain the existing failure behavior. Alignment
checking (#AC), debug traps and general segment/prefix completeness are not
qualified here.

## Validation and independent review

The native AMD64 corpus contains **89,120 packed vector cases**. Ten byte
operations cover every one of the 65,536 possible byte operand pairs, eight
pairs per vector. All eighteen operations also run endpoint combinations and
deterministic random vectors. Results are compared with the production helper,
a scalar model and actual MMX instructions. The hardware harness additionally
checks unchanged host flags and MMX tag/TOP/destination-exponent effects, then
restores the saved host FX state.

The ordered corpus digest is:

```text
6a4c7496a5e4a2853d36ec25a619710139e3ad4cc2068c4fdc1042dd0c4bc524
```

Each guest execution mode runs **19,944 controls** for register addressing,
operand reads, fault rollback, page permissions, MMIO refusal, accessed-bit
aliasing, prefix separation, truncated/faulting instruction fetch and the
unchanged CPUID contract. Reference and native AArch64 modes both pass. The
previous MMX transfer suite also passes its 1,129 controls in each ARM mode.

| Qualification | Observed result |
| --- | --- |
| Local AMD64 final owner build | Arithmetic 89,120 native comparisons and 19,944 guest controls PASS |
| Local ASan/UBSan | Same arithmetic and guest controls PASS; leak detection disabled in this environment |
| WSL native AMD64 oracle | Same 89,120 native comparisons, digest and guest reference controls PASS |
| WSL AArch64 build/execution | 16 recorded commands, driver exit 0; reference/native controls and default-disabled targets PASS |
| ARM default-object parity | Candidate and base `x64_run.c`/`x64_lift.c` objects byte-identical without the diagnostic macro |
| Independent fresh `-O0` build | Owner diagnostic and default-disabled targets PASS |
| Independent native word oracle with UBSan | 1,179,648 packed cases / 4,718,592 word results PASS |
| Independent combined exception probe | 126 EM/TS/pending-x87 combinations PASS before MMIO or operand A/D changes |
| Final combined SSE suite | Host USIR and ARM USIR/native AArch64 PASS; default-disabled profile PASS |

The independent reviewer used MM6/MM7 rather than the owner's MM0/MM1 oracle
and swept all 65,536 word values against twelve saturation endpoints/patterns
for all six word add/subtract operations. The review report, source programs,
command arguments and stream hashes are retained under `independent/`.

The combined SSE regression formerly classified three newly supported MMX
bytes as negative witnesses: `0f eb c0`, `0f ef c0` and `0f f8 c0`. They are
now exact-byte positive POR, PXOR and PSUBB controls, with OSFXSR disabled,
MMX/x87 state expectations and XMM preservation checks. The first combined run
that exposed stale PXOR refusal is retained under `host/integration-first/`.
The final host and ARM runs include all three positive replacements. No
failure record was relabelled as a pass.

## Evidence identity and reproduction

Arithmetic source commit: `ec20fe342ceab383db87075b715a7ec8a2222b26`, based on
`45e46bd69d12dafd7dc7b9115c1d99784091ab31`.
Combined-test/CI follow-up: `783fc9f324ccca81f0e5593c7c1b276ef36a8bd6`.
The intervening local `6a59dd7` is a copy of the root test correction
`0d04fe6fe3e4d69ab48af848053f99de344b12d1`, not another production change.

The evidence directory is `docs/evidence/p1-mmx-integer-alu-20261218/`.
`source-freeze.json` seals the qualified files and both patches used to
reconstruct the base and candidate from the immutable WSL donor. The ARM
driver checked the donor commit/tree/clean status before and after the run.
The later full-SSE run copied the frozen inputs into a separate directory,
applied only the fixture correction and verified the original inputs again.

The first ARM driver ran 16 commands in 85.94 seconds. The combined SSE
follow-up ran four commands in 25.51 seconds. The recorded toolchain is
GCC 15.2.0 and qemu-aarch64 10.2.1, with Cortex-A57 compilation flags and
static AArch64 executables. This was user-space emulation on WSL; it was not
physical Switch execution.

To reproduce the host gates from this source state:

```sh
make -j2 build/x64-mmx-alu build/x64-mmx-alu-default \
  build/x64-system-mmx-transfer build/x64-system-sse-move
./build/x64-mmx-alu
./build/x64-mmx-alu-default
./build/x64-system-mmx-transfer
./build/x64-system-sse-move
python3 docs/evidence/p1-mmx-integer-alu-20261218/verify.py
```

The evidence verifier checks the sealed historical qualification, command
results, stream hashes, source identity and independent review. It does not
assert that every future integrated HEAD has the old source bytes. The
combined CPU CI workflow also runs both new MMX ALU targets and requires the
native MMX result when running on its ARM64 runner.
