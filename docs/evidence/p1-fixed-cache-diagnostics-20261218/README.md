# Fixed-cache diagnostics: qualification evidence

This packet qualifies opt-in observations. It does not claim a hardware speedup
or a new physical guest boot. The [handoff](../../P1-FIXED-CACHE-DIAGNOSTICS-20261218.md)
defines every counter, overflow rules, configuration ABI and the next experiment.

## Result

- Isolated AArch64/QEMU controls: **PASS**, 22 commands, driver exit 0,
  99.5407504 seconds. The final three CLI commands intentionally return 3 for
  synthetic HLT; they are not failed gates.
- Direct and 2way, each with observations off/on: 24 synthetic steps per build,
  including 22 native/reference differential steps and two injected host errors.
  Off/on stdout and sync stderr match exactly within each geometry.
- Three default AArch64 compiler objects and three default AMD64 objects are
  byte-identical between baseline and candidate.
- Real CLI aggregation, default silence, final snapshot and seed redaction
  pass; numeric overflow controls pass.
- Frozen source review and independent receipt/object readback review pass.

The complete raw export is [qualification.json](qualification.json),
115844 bytes, SHA-256
`156c05c6e5c6b062c8ccd499d0c30cbfe67335697b9fa2c75153afe7918ff303`.
Its 57 records contain exact file bytes represented as UTF-8 text with recorded
lengths and hashes. The [export receipt](export-receipt.json) also pins the
original transfer envelope. Source seals are in [source-freeze.json](source-freeze.json).

The existing v3 source donor remains at
`f393c2468a791dbaf3c8d740eebcc2539623e246`, tree
`a3a37993b2203f63f440b75341591e6fed73adf5`, clean before and after the test job.
The feature's Git base is `30b827cc51754827f05d36b3be45ff78338350b1`; intervening
base differences are documentation, not the tested source files. The transferred
patch was checked against the donor's Git index and every changed source hash.

## Review and reproduction

[INDEPENDENT-REVIEW.md](INDEPENDENT-REVIEW.md) and
[independent-review.json](independent-review.json) record the source review.
[qualification-review.json](qualification-review.json) and
[aarch64-objects-readback.json](aarch64-objects-readback.json) record its follow-up
verification of the completed ARM packet. The earlier
[host object comparison](host-default-object-parity.json) remains separately
labelled AMD64.

From the repository root, verify saved evidence without rebuilding or accessing
any device:

```sh
python3 -B docs/evidence/p1-fixed-cache-diagnostics-20261218/verify_saved_evidence.py
```

Add `--check-source` when checking this exact revision's source against its
tested seals. The handoff gives the separate bounded ARM control command.
No broad old suite, full kernel boot or physical timing test was repeated for
this counter-only change.
