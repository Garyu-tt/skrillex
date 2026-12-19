# Integrated CPU CI assertion repair — 2026-12-18

Base: `91674e6776eb6afba11326465ceafb66be9efb16`. Root owns the
separate MMU test correction and all hardware operations.

GitHub job logs `155433418406` (x86-64) and `155433419009` (AArch64),
reported for PR 1704 at `c3dd8bc3cc68c7951028428acb8833b4b13be881`, both
stop at the old noncanonical-memory expectation in
`x64_mmx_compare_pack_regression.c`. This was reproduced locally. The
same assertion in `x64_mmx_shift_multiply_regression.c` also reproduced.

Both cases now require architectural #GP, vector 13, no handler entry,
unchanged CR2/state/data/page-table A/D bits and no retired instruction.
MMIO and missing backing still require generic memory refusal; page faults
retain their error-code checks. No production fault behavior changed.

Executing the actual workflow exposed two further stale boundary assertions:

- LOCK MOVDQU is now a decoded #UD. Its old refusal row moved into the
  existing eight-control #UD matrix, retaining pending-x87/state checks.
- PMINUB now supports FS addressing and precise LOCK #UD. The old refusal
  rows became an actual segmented read/result check and eight #UD control
  cases with unchanged architectural state. Unrelated MMX, repeat, VEX and
  EVEX refusals remain.

## Validation

The final complete shell step was copied verbatim from
`.github/workflows/x64-cpu-integration.yml` and executed with
`EXPECTED_ARCH=x86_64`. It exited 0: all 22 binaries, the historical x87
memory verifier, actual AMD64 memory-fault oracle, build-tool unit tests,
and the reference Linux-direct CPU/PIT profile passed.

The separately suspected `verify_sse_softfloat_evidence.py` passes under
Python `-O` without changes. This workflow does not invoke that verifier.
Historical logs, source-freeze records and seals remain unchanged.

Full fetched CI logs, reproduced failures, exact shell script and final
outputs are in `/workspace/scratch/bbd0941aa1fa/integrated-ci-validation/`.
The local run identifies the base commit plus this test-only working delta;
it is not a new GitHub or AArch64 run. AArch64 CI must run after integration.
No CPU source, CPUID bit, runtime flag, guest file or physical artifact changed.
