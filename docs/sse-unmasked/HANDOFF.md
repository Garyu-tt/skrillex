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
