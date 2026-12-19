# Independent FX state-control review

Reviewer: `/root/cx8_recovery`, separate from the FX implementation owner.
Scope: exact five source inputs hashed in `result.json`, read from the
`skrillex-fx-controls` worktree. The inputs remained unchanged during this review.

Result: PASS for the stated diagnostic subset. No blocker was found in the
reviewed implementation. This does not qualify or promote CPUID.FXSR/SSE/SSE2.

The review checked these relationships in production code:

- New enum values append after the old terminal XMM value; legacy FXRSTOR is
  excluded from the XMM range, while both MXCSR opcodes enter the SIMD control
  gate explicitly. Integration with new MMX/PMINUB members must preserve this.
- Legacy and REX.W restore forms share the existing FX decoder but choose
  distinct pointer/selector layouts. REX.R remains a group-opcode bit, and
  REX.B/X are used for effective addresses. Reserved FOP bits are masked by
  the shared decoder; physical x87 slots are reconstructed through TOP.
- LDMXCSR stages the four-byte read and validates the fixed `0xffbf` CPU mask
  before committing either A/D updates or architectural MXCSR state. The
  untrusted image MXCSR_MASK does not widen this mask. STMXCSR stages all
  destination bytes before writing and invalidates translated code afterward.
- Legacy/wide FXRSTOR checks the entire 512-byte range, performs reserved-MXCSR
  validation before state updates, and routes alignment/validation #GP through
  the existing guest exception path. #NM/#UD checks precede operand access;
  MMIO callbacks cannot occur through the checked RAM-only address space.
- Existing exclusions for OSFXSR=0, unsupported segment/address-size prefixes,
  LOCK, and the prepared platform's #AC boundary remain visible as refusals.
  They must not be reported as a complete architectural instruction family.

A fresh independent `-O0 -g` build ran `x64-fx-controls` and
`x64-fx-controls-default`. Both exited 0 with empty stderr. Raw commands,
timings and stream hashes are in `result.json`; the implementation owner can
copy this complete report and logs into the final evidence package.

The owner's nonzero FCS/FDS observation is a real vendor/readback difference,
not evidence that the hardware oracle passed those selector values. Keep its
raw failure and mark the emulated selector layout as specification-derived.
Intel's primary instruction description gives the legacy selector layout and
EM/TS #NM conditions; its online model is explicitly a preview, with the
published Intel SDM remaining authoritative:
https://intel.github.io/SDM/instruction/FXRSTOR.html
AMD's primary instruction guide also describes the EM/TS exception conditions:
https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/26569.pdf

ARM execution and native AMD64 oracle results belong to the implementation
owner's separate qualification. They were not rerun or fabricated by this
review. No Switch, serial, USB, WSL lifecycle or network operation was used.
