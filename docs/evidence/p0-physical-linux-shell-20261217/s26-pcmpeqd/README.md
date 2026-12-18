# S26: PCMPEQD initialization and the selected PT_LOAD sort

## Confirmed predecessor

Physical sample 26 used source `19f53a8d2926f6ae1d70a9bd503b45d6a2170ce8` with the unchanged pinned Linux/BusyBox inputs. The earlier PCMPEQB memory boundary passed. Execution stopped at `0x45b2ba`, `66 0f 76 c0` (PCMPEQD xmm0,xmm0), after 121,426,998 retired instructions and 29,291 calls. The UART still ended at `Run /init as init process`; an init-script body or prompt had not appeared.

All 26 final stop/guest-state lines from the physical archive match the auxiliary x86 reference exactly. This includes all 16 GPRs, `rflags=0x246`, `defined_flags=0x7b`, FX initialized/MXCSR, all 16 XMM arrays, instruction bytes, and the operand probes. RSI=`0x1540` returned zero probe bytes; no memory contents or reason for that empty probe are inferred. RDI=`0x5ee180` returned 64 bytes. See `physical-stop.log` and the archive/runner hashes in `captured-inputs.json`.

## Two bounded instruction forms

Both forms remain under `SKR_DIAGNOSTIC_TRACK_OS_XMM`:

- **PCMPEQD XMM,XMM, `66 0F 76 /r`, register only.** Compare four independent dwords. Each complete destination dword becomes `0xffffffff` or zero. A temporary result preserves all old source/destination bytes, including self-aliasing. Flags, GPRs, MXCSR, x87 and other XMM registers remain unchanged. The memory, MMX, VEX and unadmitted prefix forms stay closed.
- **MOVHPS XMM,m64, unprefixed `0F 16 /r`, memory only.** Read exactly eight checked RAM bytes into the high 64 bits, preserving the old low 64 bits. It shares the established staged half-load behavior with MOVHPD, accepts an unaligned operand, and preserves transaction/control/fault behavior. The register MOVLHPS form, unprefixed MOVLPS, stores and other neighbors stay closed.

CR0.EM/CR4.OSFXSR #UD precedence over CR0.TS #NM remains unchanged. Memory access remains RAM-only, with full validation before operand A/D updates or XMM commit. Default and systemless gates and CPUID advertisement are unchanged. The AArch64 focused-test targets now also depend explicitly on the previously added pinned strcmp fixture header.

Primary architecture references: [Intel SDM PCMPEQB/PCMPEQW/PCMPEQD](https://intel.github.io/SDM/instruction/PCMPEQB-PCMPEQW-PCMPEQD.html), including independent dword equality and unaffected flags, and [Intel SDM Volume 1, SSE data transfer instructions](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf), section 10.4.1.1, describing MOVHPS high-quadword transfer with the low quadword preserved.

## Why MOVHPS is included

The entire immediate initializer `[0x45b2a0,0x45b437)` and its relevant helper/sort code were inspected. The observed checkpoint follows the branch that selects the main-object PT_LOAD path. The next instructions create all-one XMM0, store it with existing MOVAPS at `0x5ec420`, and call `0x45adb0`.

The helper scans 56-byte ELF64 program headers, compares `p_type` against `PT_LOAD`, and counts/builds records. The pinned BusyBox has four PT_LOAD headers, so its contribution already exceeds one. The initializer's count-greater-than-one branch calls the sort at `0x45ad10`. That sort reaches `MOVHPS xmm0,[r8+8]` at `0x45ad7d` even when the selected minimum record aliases the current record. Thus already ordered ELF segments still require this form. Other vector instructions in these inspected routines were already supported.

`pinned-program-headers.json` preserves the exact 616 header bytes, SHA256, all 11 decoded headers and the four derived test records. The first two record qwords are `p_vaddr+l_addr` and that start plus `p_memsz`; captured `l_addr` is zero. The third is the captured main link-map address. The fourth is zero because this pinned ELF has no PT_GNU_EH_FRAME and helper `0x45ac80` sets zero in that case. These records are derived test inputs; future allocated record addresses and actual runtime list contents/count were not captured. Additional dynamic records could extend the list without changing the need for the sort.

`pinned-initializer.txt` and `pinned-helpers.txt` retain the disassembly and `captured-inputs.json` records exact code VMAs, file offsets, lengths and hashes. No replacement function, allocation stub or assumed later physical state is used in the exact checkpoint regression.

## Verification

The exact captured-state regression executes **three actual instructions**, separately checking PCMPEQD, then MOVAPS and CALL. XMM0 becomes 16 bytes of ones, exactly those bytes are stored at `0x5ec420`, and the call writes its exact return address and reaches `0x45adb0`. The test deliberately ends at that callee entry. Captured GPRs, both flag fields, FX initialized/MXCSR and every XMM byte are used directly; x87, other FX metadata, target pre-store contents, paging and stack bytes are synthetic fixture state.

The focused checks additionally cover:

- 4,608 PCMPEQD register cases: all 16×16 destination/source pairs, self-aliasing, all-equal inputs, one mismatch at each of the 16 byte positions, and simultaneous mismatches in all four lanes. A single byte mismatch must clear the whole corresponding dword, distinguishing this instruction from PCMPEQB.
- The exact 157-byte sort with all 24 permutations of the four pinned PT_LOAD-derived records at three allocation offsets: 72 complete calls. This includes already ordered/self-swap behavior, nontrivial permutations, unaligned buffers and a page-crossing MOVHPS read. Full 32-byte records and all surrounding memory, the return stack, callee-saved GPRs and unaffected XMM state are checked.
- MOVHPS across all 16 XMM destinations, exact eight-byte reads at the end of a page with the next page absent, preserved low halves, read-only sources, high-register SIB addressing, page/permission/MMIO/unbacked failures, noncanonical refusal, control priority, truncated fetch and prefix/default/systemless boundaries.

`candidate.json`/`.log` record the forced strict diagnostic/default builds and successful runs, including all earlier S15–S25 regressions. `old-negative.json`/`.log` build the identical new test against unchanged production source/header files from `19f53a8d2926f6ae1d70a9bd503b45d6a2170ce8`; compilation succeeds, then the new physical checkpoint fails with unsupported status 5, zero retirement and exact RIP `0x45b2ba`. Receipts identify the same test and pinned-header hashes.

These are host regressions. Passing them does not establish a later physical boot milestone; the candidate still needs the next Switch run.

Independent review by `github_audit` approved both forms, the checkpoint, lane/transaction matrices and bounded sort. The reviewer reran both binaries, verified all 81 unchanged baseline production/header files and matching receipts, matched both embedded code fragments to the pinned slices, and independently decoded all 11 raw ELF headers and four derived records. No remaining blocking defects were reported.
