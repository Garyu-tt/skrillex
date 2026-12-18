# CI regression repair — 2026-12-18

## MMX fault expectation

Base: `46f5b35480b562d78b126ba290b59214e73ad4ef`.

The focused `x64-mmx-alu` test reproduced the assertion at
`tests/x64_mmx_alu_regression.c:153`. Its noncanonical operand still expected
the old generic memory refusal, although the integrated MMX address path now
reports architectural #GP. The expectation now requires interrupt vector 13,
no handler entry, and unchanged CR2. Existing checks still require unchanged
MMX state, RIP, data and page-table A/D bits, no retired instruction and no
MMIO access. The separate page-fault, MMIO and missing-backing cases remain.

After the test-only correction, the focused suite passed 89,120 native
arithmetic cases and 19,944 guest cases; the default-disabled control passed.
Full local logs are in
`/workspace/scratch/bbd0941aa1fa/ci-historical-validation/mmx-*`.

No production CPU behavior, CPUID bit, physical build or historical
qualification artifact changed. Root retains ownership of hardware testing.

## Historical SoftFloat evidence

Both reported failures were reproduced: the foundation verifier rejected
today's extended `include/skrillex/x86_softfloat.h`, and the ext80 verifier
rejected today's expanded vendor manifest. These scripts mixed historical
qualification identities with current source files.

The repair preserves both complete historical evidence directories without
changes. Two archives under `docs/evidence-sources` contain the exact 55 and
90 historical source files, recovered from Git and checked against the
original sealed hashes. See that directory's README for recovery identities,
container hashes and validation semantics. Verifiers now bind historical
results to those bytes, label their output explicitly historical, and audit
current vendor integrity separately. The existing current numerical CI
build/run steps remain enabled. No numerical code or CPU feature changed.

Validation on this lane:

- Both complete historical validators pass with normal Python and `-O`.
- The archive helper passes one valid control and 15 refusal controls across
  three test groups, under normal Python and `-O`.
- Both `--strict-source` modes reject this extended checkout as expected:
  foundation at `source/x86_softfloat.cc`, ext80 at the changed Makefile.
- Both original evidence directories have zero Git diff. Their original
  inventories, logs, source-freeze records and seals remain intact.
- The independent `repo_state` agent reviewed the frozen source helper and
  both verifier deltas read-only and found no blocker. It did not repeat the
  test runs.

Full local logs are in
`/workspace/scratch/bbd0941aa1fa/ci-historical-validation/`. Existing large
numerical corpora were not rerun for this verifier-only repair; their
current CI execution remains a separate requirement. No GitHub operation,
laptop operation, hardware action or physical-build qualification occurred
in this lane.
