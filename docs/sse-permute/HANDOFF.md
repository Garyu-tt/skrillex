# SSE2 shuffle, insert and extract continuation — 2026-12-18

Base: root b6c7f2c83b01e3c07c8a1f8faa16289b01e0f523.
Local clone: /workspace/scratch/bbd0941aa1fa/skrillex-sse2-permute.
Branch: fix/sse2-permute-20261218.

## Prior small commits

0372bb1f60d35f773763d46c760eca6be79c133a corrects the obsolete MMX LOCK
negative for 66 PXOR and adds 40 explicit SIMD #UD controls. Other refusals
remain. Result: 836 native AMD64 / 5,961 guest cases and ordinary profile pass.

45a8fa8d4141049e732da8e69833c2c17c21b42c adds explicit clean check/check-aarch64
prerequisites for late moves/integer/lanes includes. Make expands the original
prerequisites before those includes, so HOST_TESTS additions alone were
insufficient. The new permutation include attaches its prerequisites too.

## Implementation

PSHUFD, PSHUFLW and PSHUFHW now support their complete legacy register and
aligned m128 operands in the tracked profile. The untouched half of low/high
word shuffles is copied from the source. PINSRW supports GPR and exact m16
sources, modifies one selected destination word and preserves the other 14
bytes. PEXTRW extracts to an extended GPR, clears its high bits and correctly
publishes RSP when it is the destination. Immediate high bits are ignored for
word selection. All source state is snapshotted before destination writes.

The decoder supports extended registers, ignored REX.W, FS/GS/address32,
RIP-relative operands including the trailing imm8, and explicit LOCK #UD
before state or operand checks. Conflicting mandatory prefixes, VEX and the
invalid memory source form of legacy PEXTRW remain refused. Three system
opcodes are appended after SSE_INTEGER_SHIFT_IMMEDIATE; earlier enum values
are unchanged. CPU bits, MXCSR, x87/MMX tags and integer flags are untouched.

## Verification

- 768 real AMD64 comparisons: shuffle lane selectors, all eight insertion/
  extraction indices with high immediate bits, high registers, self sources,
  register/memory operands and ignored REX.W. Native memory operands end
  immediately before PROT_NONE; PINSRW reads exactly the final two bytes.
- 830 guest cases additionally cover RIP/address32/GS, insertion from RSP,
  extraction to RSP, accessed-PTE alias observations, LOCK/control ordering,
  absent/supervisor/MMIO/canonical/alignment faults and a missing imm8 fetch.
- Portable native-qualified FNV-1a corpus: b34ccd78bf6540b5.
- Dedicated suite and full existing SSE startup regression pass UBSan.
- Ordinary profile refusal passes. Five obsolete shuffle refusals became
  explicit positive decode controls; remaining negative rows are retained.
- Independent review by sse_baseline found no blocker. No suite was repeated
  for that review. It owns floating bitwise/unpack/MOVMSK, without overlap.
- make -qp confirms all eight late move/integer/lane/permute targets are
  prerequisites of both check and check-aarch64.

Logs: /workspace/scratch/bbd0941aa1fa/sse2-permute-logs/.
No production or numerical failure occurred in this lane. ARM64 and physical
qualification remain root's next gate; this lane made no device writes.

## Independent root build review

Skrillex 2056ad6 is opt-in, requires both numerical backends and unmasked SSE,
and prints an explicit experimental marker. Exoboot passes the profile flags
to the runtime and stock-gate builds and links both SoftFloat archives from
a fresh output tree. No default capability change was found.

The review identified an evidence gap: only the packaged manifest originally
marked the profile/release qualification; the default qualification receipt
still printed qualified=true without that scope. Root was asked to propagate
profile and release_qualified=false to all receipts/output, pin/report the
newly used C++ compiler, and replace the broad complete-current-SIMD wording
with the actual executed control scope. Passing the stock CPUID gate is a
fault-finding prerequisite and cannot qualify the complete ISA.
