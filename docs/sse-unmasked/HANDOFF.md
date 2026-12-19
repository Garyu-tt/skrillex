# SSE lane handoff — 2026-12-18

Branch `feat/sse-unmasked-resume-20261218` began at integration `0130767`.
The previous clean research branch at `5cdc74f` remains preserved. Its research
note was replayed as `6f60ccc`; all implementation in this lane is new.

Implemented actual-MXCSR numerical entry points, opt-in unmasked arithmetic,
#XM delivery/#UD fallback, focused native/guest regressions, runtime targets and
native ARM/AMD64 CI coverage. No CPUID or guest source changes.

Full local logs live at
`/workspace/scratch/bbd0941aa1fa/sse-unmasked-validation/`:
`combined-build.stdout` (masked regression), `native2.stdout` (native corpus),
`ubsan.stdout` (final unmasked UBSan including sticky-only controls), with
matching stderr files. The first compile failure was a test digest API typo,
corrected before the successful results. The older `native1` run predates the
expanded mixed-lane corpus and handler-retry control.

The host `ld16-reference-sse-unmasked` runtime also links successfully;
`runtime.stdout`/`runtime.stderr` retain the build. Pending validation: root
integration/review and GitHub native ARM64 check. Do not equate any component
test with KDE boot.
See `docs/P1-SSE-UNMASKED-20261218.md` for the precise remaining baseline gaps.

MIN/MAX, all eight legacy CMP predicates and COMI/UCOMI are now implemented.
`compare-ubsan-final.stdout` confirms 5,632 native/guest cases plus decoder
controls; `compare-ubsan.stdout` also confirms the prior unmasked suite remains
unchanged. See `docs/P1-SSE-COMPARE-20261218.md`. Next reserved lane: scalar
integer/float and float-width conversion instructions. Scalar moves are
explicitly left available for root/another worker; this lane does not own them.

Scalar conversions are implemented and frozen for review: 17,920 native AMD64
vs guest cases and 168 register/RSP/alias/fault controls pass. Final corpus:
`4d65b6ad46f850dcbbc14db2b78e380a1fc5c23aa83f2fa83544f8c95ea3be60`.
Logs: `convert-native2.*`, `convert-ubsan.*`; the latter also contains the
ext80 library build after moving four existing helpers into the common list.
See `docs/P1-SSE-SCALAR-CONVERT-20261218.md`. On integration, append the two new
SSE_CONVERT enum values after the current root enum tail to retain the numeric
identities of concurrently added x87/move operations.

Final scalar conversion UBSan run PASS; shared ext80 library links successfully.
Independent read-only review by the parallel moves/MMX worker found no blocker
in conversion width selection, trap-before-commit, RSP/zero-extension behavior
or the shared-source build lists. The reviewer did not repeat the numerical
suite. Physical/ARM acceptance remains root-owned.

Scalar conversion commits: `9c3d689` (vendor/shared numerical helpers),
`3a0544d` (decode/runtime/fixtures). Eight packed conversions now reuse that
API: native 10,240 cases and 104 controls PASS, digest
`acbfc55214cdc643e078af96a48dc962e8d09a4476d967f847da0905cd105364`.
The scalar corpus also remains unchanged after generalizing the executor.
Independent read-only review by the packed-integer worker found no blocker.
The packed fixture's first build failed only on misleading-indentation
warnings; those were corrected before the successful native run. Logs:
`packed-native.*`, `packed-scalar.*`, `packed-build2.*`.
See `docs/P1-SSE-PACKED-CONVERT-20261218.md`; final packed and scalar UBSan runs
PASS (`packed-ubsan.stdout`, empty stderr). No further local numerical run is
needed before integration; physical/ARM execution remains root-owned.
