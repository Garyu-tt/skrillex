# Independent MMX integer ALU review

Result: **PASS for the declared diagnostic subset; no blocking defect found.**

Reviewed the frozen six-file implementation and the three unchanged related
source/test identities in `mmx-alu-validation/source-freeze.json`. All nine
file hashes matched both before and after the independent builds. No owner
source was edited. The exact commands, stream hashes and elapsed times are in
`result.json`.

The production helper implements exactly eighteen original MMX operations:
wrapping byte/word/dword addition and subtraction, signed and unsigned
saturating byte/word addition and subtraction, and PAND/PANDN/POR/PXOR.
Width and add/sub selection agree with the accepted opcode list; the signed
conversion and saturation arithmetic avoid narrowing ambiguity and signed
overflow. PANDN applies complement to the original destination. The source
operand is captured before destination mutation, including equal registers.

The decoder keeps MMX physical register selection independent of REX.R and
register-form REX.B. REX.B/X still apply to memory addressing. The executor
recognizes the appended enum members explicitly, admits them at CPL 3, and
shares the already qualified MMX/x87 alias protocol. CR0.EM, CR0.TS and pending
x87 exception checks precede operand staging; CR4.OSFXSR is not required for
MMX. Full-span RAM staging precedes register/tag/TOP changes. A successful
memory read commits only the staged accessed-bit effects; unsupported MMIO,
missing physical RAM and split faults leave the destination and FP state
unchanged. The helper has no failure path for any accepted opcode after that
read. No CPUID feature bit is changed.

## Independent execution

- Fresh `-O0 -g` builds of the owner's diagnostic and default-disabled
  targets passed. The native AMD64 corpus has 89,120 cases; the guest reference
  matrix has 19,944 cases and retains the native corpus digest.
- A separate UBSan native AMD64 oracle used MM6/MM7, not the owner's MM0/MM1
  oracle. It swept all 65,536 possible word values against twelve saturation
  endpoints/patterns for all six word add/subtract operations: **1,179,648
  packed cases**, or 4,718,592 individual word results, all equal to hardware.
- A separate system-execution control tested all seven nonempty combinations
  of EM, TS and pending unmasked x87 exception across all eighteen operations:
  **126 cases**. The resulting priority was #UD, then #NM, then #MF, before a
  deliberately mapped MMIO operand. No MMIO callback, operand accessed/dirty
  bit, or x87/FX payload change occurred.

The two small independent programs are retained as `word_oracle.c` and
`priority.c`. Their includes resolve from the repository root; the recorded
commands show the source-root include path used during this review.

## Scope and integration boundary

This review covers eighteen arithmetic/logical operations under
`SKR_DIAGNOSTIC_TRACK_OS_XMM`, not the complete MMX feature. Packing, unpacking,
compare, multiply and shifts remain separate families. It does not assert
guest SMP, SSE readiness, full x87 support or physical Switch acceptance.
Address-size override and rejected prefix forms retain the prepared profile's
documented refusal behavior; this is not a general #UD dispatcher or #AC
qualification.

The owner's integrated SSE refusal table must replace `0f eb c0` with a
positive POR control because that encoding is now supported. The owner has
identified and is updating that integration test independently; it does not
change the arithmetic source reviewed here. The owner's separate ARM results
are not relabelled as execution performed by this reviewer.

Primary architectural references used in review:

- [Intel SDM: PADDSB/PADDSW](https://intel.github.io/SDM/instruction/PADDSB-PADDSW.html).
- [Intel SDM Vol. 3A, control-register and MMX exception rules](https://cdrdv2-public.intel.com/835754/253668-sdm-vol-3a.pdf).
- [Intel SDM documentation changes, SIMD/MMX exception table](https://cdrdv2-public.intel.com/868136/252046-081-sdm-change-document.pdf).
