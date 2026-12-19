# Independent coordinator review: scoped MMX state transfer

Reviewed production source frozen in `mmx-transfer-validation/source-freeze.json`.
No reviewer edits to the candidate worktree were made; an isolated
`BUILD_DIR=build-root-mmx-review` compiled and executed the candidate and
default-disabled regression programs.

Result: **PASS for the diagnostic transfer scope**, pending the author's ARM
qualification and final evidence sealing. The independent AMD64 host run
reports 1129 reference controls and 181 real instruction-oracle cases. The
default build continues to refuse the new forms and CPUID.MMX remains clear.

The decoder appends enum values, explicitly separates MMX from the XMM range,
ignores REX extensions for the eight physical MMX registers, and uses REX for
the corresponding GPR/address operands. Register and memory directions,
32-bit zero extension and the special RSP architectural writeback are covered.
The runtime checks EM/TS/pending x87 exceptions before operand access, does
not impose OSFXSR on MMX, and commits shared x87 tags/TOP after staged RAM
access. The native oracle covers EMMS at all eight initial TOP values.

The FNSAVE correction was checked against both the MMX witness and the separate
actual FRSTOR→FNSAVE program. The latter reports full-tag reclassification
55ff→a1ff without an intervening MMX instruction, supporting the correction
outside the MMX-specific path. Original wire codecs are not changed.

Sixteen additional LOCK-memory refusal controls execute without retirement,
MMIO callbacks, page A/D changes or CPU-state mutation. **LOCK #UD delivery is
not implemented by this scoped patch**; address-size overrides and other
unsupported prefixes remain explicit boundaries. These restrictions preclude
claiming a complete MMX feature or complete baseline ISA.

No physical Switch run, KDE or guest graphics acceptance is inferred from this
review. The live S31 still uses its immutable earlier source and binary.
