# Independent LEA67 review

Reviewed production source SHA256:
`278cca6e7fb1b5fcb93db05ec47a5e272cf7300442301f97ddc930240b21cd81`.
This matches the author worktree at review time. The reviewer used a separate
local clone and did not modify the author's files or contact any equipment.

## Production verdict

No blocking defect found in the scoped LEA decoder or its register effects.
The fallback is restricted to System Mode after ordinary decode refusal.
The existing ModR/M and SIB parser supplies RIP-relative length, special raw
base fields and extended registers. Address32 arithmetic wraps before a
64-bit destination is zero-extended. Word writes preserve upper destination
bits, dword writes clear them, segment bases are ignored, and no data memory
operation is emitted. REX order, ignored legacy prefixes, invalid LOCK/register
forms and the 15-byte limit were checked independently.

`tests/x64_lea_prefix_independent.c`, SHA256
`bb786cafb9827d2f53fa69384c7d90829f21aea0a1ab8c908ff0272d96405904`,
passed on local Linux AMD64 with both the ordinary build and the five-flag
experimental profile. Each run compared 1,204 real AMD64 executions with the
USIR reference, checked 1,882 truncated encodings, four invalid forms and
preserved application-profile refusal. All 16 GPRs, flags, null guest memory
and absence of load/store/atomic IR were checked. The existing test matrix
was reused unchanged for the second profile.

`full-profile.json` records exact compiler arguments, source/header/test seals,
the full-profile binary seal and execution result. `full.stdout` and
`full.stderr` are the captured outputs. This is actual AMD64 and reference
qualification; it is not AArch64 QEMU or physical Switch qualification.

## Integration findings sent to root

1. The initial author system fixture provided neither a mapped LAPIC nor an
   interrupt source. Its CPL3 state also lacked a loaded GDTR. These violate
   the existing runner admission contract and explain the saved
   `host-default-01.stderr` invalid-argument failure before guest execution.
   Root owns the fixture correction and its rerun.
2. The appended build fragment adds `HOST_TESTS`/`AARCH64_TESTS` after the
   generic check prerequisites were expanded. Make's database confirmed that
   neither generic check target depends on the new binary, although its
   recipe will include it. Explicit late prerequisites or an earlier append
   are required. Root owns this correction.

The dedicated existing target is `make BUILD_DIR=build-lea-address
check-x64-lea-address`. It builds and runs ordinary and full profiles after
the fixture correction. The two cross-build targets already exist as
`build-lea-address/aarch64/x64-lea-address` and
`build-lea-address/aarch64/x64-lea-address-full` with the same BUILD_DIR.

## Final integration review

Root corrected the author fixture without changing the reviewed production
source. The final test SHA256 is
`41249ccd313d2a41307dbc3b2c05cf116c5d9cdd0ec945d3a9babe153ad0e3bf`.
The reviewer inspected the mapped LAPIC and the loaded GDT: selectors 27/35
refer to actual present DPL3 code/data descriptors, with a matching table
limit. The same setup is used by the ordinary and fetch-boundary controls.

The Makefile test-list additions now precede check prerequisite expansion.
A fresh `make -pRq check check-aarch64` inspection confirms both LEA
prerequisites are present. CI executes LEA in separate ordinary/full build
directories and requires the actual AMD64 oracle marker on x86_64 and the
native mode-1 marker on AArch64. The existing `set -euo pipefail` and explicit
runner architecture checks remain intact. Both initial integration findings
are resolved; no new blocking issue was found in the fixture or CI changes.

Final source verdict: PASS for the exact production hash above. The new
AArch64/physical qualification remains a separate downstream gate. This
review did not rerun the author's entire matrix.
