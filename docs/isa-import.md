# Reproducible x86 ISA catalog import

Skrillex imports encoding metadata from a pinned Intel XED revision instead of maintaining an informal mnemonic checklist. The importer is additive: it does not replace the existing interpreter and it never promotes imported metadata into an implementation claim.

## Source and license

The source lock is `isa/x86/xed-source.json`. It records the official Intel XED repository, its complete Git revision, its Apache-2.0 license, and the default import scope. The importer compares the lock to the checkout's Git `HEAD` when Git metadata is available and rejects a different revision.

The full generated catalog is intentionally a build artifact rather than a committed file. Every catalog entry retains its upstream file, line, and revision. Stable entry IDs are derived from normalized instruction identity fields, so upstream line movement does not invalidate the evidence overlay. One XED brace record can retain multiple `PATTERN` or `IFORM` values; the importer does not mislabel that aggregate as one fully verified encoding form.

Intel XED describes instruction encodings, operands, attributes, and flag effects. It does **not** provide executable operational semantics. An imported entry therefore has only the state `catalogued`.

## Generate and verify

From the repository root, with the pinned XED checkout in the workspace `work/xed` directory:

```powershell
python tools/isa/import_xed.py `
  --xed-root ..\work\xed `
  --source-lock isa\x86\xed-source.json `
  --output ..\work\xed-base-catalog.json

python tools/isa/coverage.py `
  --catalog ..\work\xed-base-catalog.json `
  --support isa\x86\support.json `
  --repo-root . `
  --output docs\generated\x86-coverage.md

python -m unittest discover -s tests\isa -p "test_*.py"
```

Use `--check` instead of `--output` with either generator to fail when an existing artifact is stale. Use `--scope all` to import every `dec-instructions` source referenced by XED's `files*.cfg` configurations; the committed summary uses the smaller `base` scope.

## Reading a local ISA test result

Record the exact commit and `python --version` with the catalog test result. On Python 3.14.4, the existing JSON nesting expectation failed in two subcases on both inventory base `941dd87c` and text-signature follow-up `1e751eef`. The eight targeted text-signature tests passed on `1e751eef`; this does not make the full suite green. Keep the compatibility check open until the complete suite passes on the reported interpreter. Do not treat either unit-test result as full pinned-corpus import or instruction execution.

## Evidence contract

`isa/x86/support.json` is a reviewed overlay keyed by the stable XED entry ID. Each claim must state all four independent stages:

- `decode`
- `semantics`
- `translation`
- `verification`

Allowed states are `missing`, `partial`, `implemented_unverified`, `verified`, and `unsupported_by_design`. Implemented states require evidence. Test and code evidence paths must exist. `unsupported_by_design` requires a rationale. A translation claim requires both decoding and semantics, and full verification requires all preceding stages to be verified.

Support is never inferred from `ICLASS`. For example, evidence for one `ADD` encoding does not imply support for all operand widths, ModRM forms, prefixes, or modes associated with `ADD`.

The overlay covers fifty-eight exact XED entries exercised by USIR
differential tests. Evidence includes selected no-prefix IA-32 memory MOV
and LEA forms, 32-bit and 64-bit AMD64 register forms, and all short and near
AMD64 conditional branches. Several XED entries also describe other operand
sizes, modes, prefixes or memory forms. The freestanding C3 completion is
recorded as partial decoding because it omits architectural stack effects.
