# S25: aligned PCMPEQB memory operand in pinned strcmp

## Confirmed predecessor

Physical sample 25 ran source `80cf9032055c64d01812c80779bdc965bb6eb9c0` on the same Switch and pinned guest inputs. It stopped before `66 0f 74 0f` at `0x4ba06c`, after 121,404,804 retired instructions and 29,288 calls. The preceding register MOVDQA, PSRLDQ and POR path passed. The guest UART still ended at `Run /init as init process`; there was no init-script body or shell prompt.

The Switch run's final stop line, all 16 GPRs, RFLAGS and defined-flags mask, FX initialized/MXCSR fields, all 16 XMM byte arrays, instruction window, and both 64-byte RSI/RDI windows match the independent x86 host reference byte for byte. `captured-inputs.json` records both runner hashes, the physical archive hash and exact lines. `physical-stop.log` preserves those lines directly from the physical archive. The reference is auxiliary diagnosis, not physical acceptance evidence.

## Narrow change

Under `SKR_DIAGNOSTIC_TRACK_OS_XMM`, admit legacy `66 0F 74 /r` with a memory operand as PCMPEQB XMM,m128. Compare each old destination byte with the corresponding staged source byte, producing `0xff` for equality and zero otherwise. The complete 16-byte source is validated as RAM and read before the destination is committed. GPRs, flags, MXCSR, x87 and other XMM registers are unchanged.

The legacy memory form requires 16-byte alignment. The existing SIMD control checks deliver #UD for CR0.EM or absent CR4.OSFXSR, then #NM for CR0.TS, before operand translation or alignment handling. A canonical unaligned operand uses the existing real #GP(0) entry, including zero error code and saved fault RIP/RF. Noncanonical addresses, including implicit SS bases, retain the established fail-closed memory boundary. MMIO callbacks are not admitted. Failed validation leaves the source, XMM payload and operand page-table A/D bits unchanged.

No other vector memory arithmetic form is opened. Default builds and systemless execution still refuse this diagnostic subset. CPUID SSE/SSE2 advertisement is unchanged.

Primary architecture references: [Intel SDM PCMPEQB/PCMPEQW/PCMPEQD](https://intel.github.io/SDM/instruction/PCMPEQB-PCMPEQW-PCMPEQD.html), which marks the legacy memory access as explicitly aligned, and [Intel SDM Volume 2B](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf), PCMPEQB's non-EVEX Type 4 exception classification and unaffected-flags specification.

## Captured continuation and startup-name coverage

The exact S25 regression begins at `0x4ba06c` with captured GPRs, flags, FX initialized/MXCSR and every XMM byte. Both operand windows are captured Switch data. Only x87, other FX metadata, paging, stack return slot and return sentinel are synthetic test state. The first memory comparison produces equality bytes `0000000000ff000000ffffffffffffff`; after PSUBB and PMOVMSKB the mask is `0xfc20`. Shifting by captured CL=10 yields `0x3f`, equal to `0xffff >> 10`, so the first branch is not taken. The next aligned block finds the common NUL at byte 7 before the later post-NUL mismatch. The 29-instruction continuation returns zero through the pinned return tail.

The whole selected strcmp implementation `[0x4b9fd0,0x4bb3f2)` was inspected, not just the current opcode. Its SSE forms are memory MOVLPD/MOVHPD; register and memory MOVDQA; register PXOR, POR, PSUBB, PSLLDQ, PSRLDQ and PMOVMSKB; and register and memory PCMPEQB. PCMPEQB m128 was the last missing form in that bounded implementation.

`tests/fixtures/p0_busybox_strcmp.h` contains the exact 5,154-byte implementation, all 16 signed jump-table entries, the pinned kernel vDSO `.dynstr`, and the BusyBox startup vDSO-name strings. Their VMAs, file offsets, sizes and hashes are recorded in `captured-inputs.json`; the full disassembly is `pinned-busybox-strcmp.txt`. The fixture covers the six names `__vdso_clock_gettime`, `__vdso_gettimeofday`, `__vdso_time`, `__vdso_getcpu`, `__vdso_clock_getres` and `__vdso_getrandom` at their actual pinned addresses.

All 36 dynamic-name/constant-name pairs run from the real function entry to a synthetic return sentinel, checking the exact unsigned-byte difference, return stack, callee-saved GPRs, unchanged source memory and absence of MMIO. These are bounded synthetic calls using pinned data; they are not a claim that every pair occurred in sample 25. This matrix exercises the known startup name/alignment combinations without implementing unrelated instructions or claiming all possible strcmp memory layouts.

## Verification

`candidate.json` and `candidate.log` record a forced strict diagnostic/default rebuild and both successful focused runs. The test additionally covers all 16 destination XMM registers with 20 comparison masks, an exact final aligned 16-byte page read with an absent next page, read-only sources, high-register SIB addressing, page/permission/MMIO/unbacked failures, all SIMD control combinations, canonical alignment #GP(0) precedence and six-qword exception frames, noncanonical DS/SS refusal, truncated fetch, prefix containment, and default/systemless gates. Prior S15–S24 regressions remain included.

`old-negative.json` and `old-negative.log` compile the identical new test and fixture against unchanged production source/header files materialized from `80cf9032055c64d01812c80779bdc965bb6eb9c0`. That build succeeds and the new witness fails specifically as unsupported at `0x4ba06c`, with zero retired instructions. This separates the missing instruction from a broken fixture. Both receipts identify the same test and fixture hashes.

These are host regression results. The new source still requires the next physical Switch run before any further boot progress or acceptance criterion can be claimed.

Independent review by `github_audit` approved the production semantics and complete focused test. The reviewer reran both binaries successfully, verified all 81 baseline production/header files, checked matching positive/negative test and fixture hashes, and independently matched all four fixture arrays and the physical checkpoint. No semantic changes were requested.
