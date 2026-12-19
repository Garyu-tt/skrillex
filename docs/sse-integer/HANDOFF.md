# SSE2 packed integer continuation — 2026-12-18

Base: root 034f747. Branch: fix/sse2-packed-integer-20261218.
Clone: /workspace/scratch/bbd0941aa1fa/skrillex-sse2-integer.

## First complete family

Implements all legacy 66-prefixed PADD/PSUB B/W/D/Q, PADDS/PSUBS B/W,
PADDUS/PSUBUS B/W, PCMPEQ/PCMPGT B/W/D, PAND/PANDN/POR/PXOR forms:
26 operations, register and aligned m128 operands. Existing qualified regular
forms retain their dispatch; the new decoder supplies missing forms and
FS/GS, address32, REX extension/W-ignore and LOCK handling.

Arithmetic uses the qualified MMX helper separately for each 64-bit half;
qword add/sub use unsigned wrapping arithmetic. This is equivalent only for
these lane-independent families. It does not interpret XMM as an MMX register,
change x87 tags, MXCSR, GPRs or integer flags. LOCK raises #UD before EM/TS or
operand faults. Ordinary profile and CPUID remain unchanged.

Memory uses staged 16-byte RAM reads, observes PTE accessed aliases, and
raises #GP for alignment. Noncanonical addresses use the established #GP/#SS
helper; MMIO stays refused. The existing general #AC boundary remains.

## Verification

- 1,664 real AMD64 register/memory cases compare complete XMM results with a
  separately written arithmetic reference, including high registers, self
  sources, ignored REX.W, signed/unsigned saturation edges and distinct halves.
- 1,690 guest cases cover those results plus FS/GS/address32/RIP, PTE aliases,
  control/LOCK/alignment priority, absent/supervisor/MMIO/noncanonical memory,
  and refusal of conflicting mandatory prefixes and VEX.
- Portable frozen result FNV-1a corpus: 541f752ecdf2e3d6. ARM64 runs generate
  and compare this same native-qualified corpus; no ARM64 execution here.
- New suite and existing SSE startup regression pass under UBSan.
- Ordinary profile refusal suite passes.
- 34 obsolete refusals moved to explicit positive decode controls; exact
  semantics are covered by the dedicated native/guest fixture.

Full logs: /workspace/scratch/bbd0941aa1fa/sse2-integer-logs/.
Initial build errors were test-only missing stdlib/formatting warnings and are
preserved in build-01/02.log. build-03, test-01 and UBSan logs are final passes.

## Full-width lane extension

The second commit adds PACKSSWB/PACKUSWB/PACKSSDW, all eight PUNPCK low/high
B/W/D/Q forms, eight variable packed shifts plus ten immediate forms,
PMULLW/PMULHW/PMULHUW/PMULUDQ/PMADDWD, PAVGB/PAVGW,
PMINUB/PMAXUB/PMINSW/PMAXSW and PSADBW. That is 31 additional binary
operations and ten immediate groups, with register/m128 forms as applicable.

The pure x64_sse_integer.h helper explicitly implements full-vector pack
and unpack ordering. Variable shifts reuse only source bits 63:0 for every
lane. Byte shifts move across the qword boundary and avoid undefined shifts
by 64. Immediate forms ignore REX.R/W while REX.B extends the destination.
The raw source operands are fully snapshotted before any destination write.

Additional native qualification: 2,600 real AMD64 comparisons and 2,601 guest
cases, including low-qword counts 0, 1, 7, 15, 16, 31, 32, 63, 64, 255,
2^32 and 2^63 while the high count qword is all ones. Immediate byte/lane
shifts cover 0, 1, 7, 8, 15, 16, 31, 32, 63, 64, 127 and 255. The frozen
portable lane corpus is 29eae45664158d55.

Final lanes suite, first arithmetic suite and existing SSE startup regression
all pass under UBSan. Default lanes refusal passes. An additional 31 obsolete
refusals now have positive decode controls (65 total). Sibling sse_baseline
independently reviewed the pure helper and decoder/executor without blockers;
no large numerical suite was repeated for that review.

Final logs: test-lanes-ubsan.log, test-integer-after-lanes.log,
test-existing-after-lanes.log, and test-lanes-01.log in the log directory
above. Initial lane build had only two test indentation warnings, fixed
before the first numerical run. No arithmetic mismatch was observed.

## Remaining contract

CPUID remains unchanged. This completes the targeted legacy packed integer
arithmetic/lane families, not the entire SSE2 instruction contract. Remaining
work includes broader move/shuffle/insert/extract variants and the shared
architectural gaps already documented by root. Floating conversions are
owned by sse_baseline. ARM64 and physical execution remain root's next gate;
this lane made no device writes.
