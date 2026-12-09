# Factory intake R112

The local factory and the production AMD64 system runtime have unrelated Git roots. This intake is intentionally evidence-only: never compile, import, execute or relabel archived GPLv3 source within the GPLv2 production closure.

Before implementing another missing opcode, run the intake lookup against the pinned archive. A match is a candidate route, **not** an admitted implementation. Immediate Group 2 shifts/rotates already have 1344 model-proven templates in R61 and bounded parity evidence in R62. PR #147 and #266 are existing source candidates on GPLv3 lines. Do not blindly cherry-pick them. Both USIR and AArch64 emitter hashes differ from the R61 proof receipt on the qualified production baseline.

Next admission work:
1. Export a neutral instruction-effect contract and independent hardware witness from the factory. Verify its provenance and redistribution rights independently of the generator.
2. Map the contract to the production USIR ABI. Re-run x86 reference and AArch64 native qualification for the exact runtime revision, including all defined flags, narrow register aliases, masked counts and rejection cases.
3. Require a compatible license and dependency closure before any linked code is admitted. For incompatible third-party helpers keep a separate-process boundary or choose a separately licensed implementation.
4. Pin only accepted runtime commits in Exoboot and replay the same kernel hash. Do not equate RV64 bounded helper coverage with AMD64 or guest boot.

Run: `python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --opcode '66 c1 eb 04'`.

This is the beginning of a shared, versioned candidate catalog; no production opcode support is changed.

## RV64 evidence lookup

The same pinned coverage archive supplies every RV64 helper name, not a manually maintained per-family list. The intake checks the full qualified/remaining partition, unique evidence revisions, per-revision counts and receipt digest format. The coverage file itself is SHA-256 pinned. The per-revision receipt hashes are provenance pointers, not an independent replay of the underlying tests.

Examples:
```sh
python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --helper fadd_d
python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --helper csrr
```

Exact names return `factory_qualified`, `not_qualified`, or `unknown`. All results are RV64-specific and have `runtime_admitted: false`. No mnemonic aliasing or cross-ISA equivalence is inferred. AMD64 opcode lookup remains deliberately limited to Group 2 candidates; broader decoder-to-contract mappings require their own evidence.

## Source artifact discovery

```sh
python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --artifact x64_uied_shift.h
```

The verified bare repository supplies all tracked paths via NUL-delimited Git tree enumeration. Exact path or basename matches are source candidates only, including any duplicate basenames. This search is architecture-independent; it does not load source code, infer semantic equivalence or confer licensing approval. CI checks discovery of the archived shift header alongside an exact RV64 helper query.

## Batch qualification planning

Use a JSON array of exact selectors:
```json
[
  {"isa":"amd64","kind":"opcode","value":"66 c1 eb 04"},
  {"isa":"rv64","kind":"helper","value":"fadd_d"},
  {"isa":"any","kind":"artifact","value":"x64_uied_shift.h"}
]
```

```sh
python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --batch blockers.json --all-helpers > queue.json
```

The optional full helper sweep adds all 1131 names from verified coverage, including 115 unqualified entries. The planner normalizes hex, deduplicates exact targets and recognized AMD64 families, preserves unique selectors, and sorts by stable SHA-256 task identity. IDs bind source/archive commits and runtime HEAD plus USIR/emitter content hashes; a different runtime revision invalidates IDs. The queue is a planning receipt, not an executable job dispatcher or proof of a clean runtime checkout. It carries existing helper/registry evidence and explicit required gates. Unknown instructions remain discovery work, not assumed equivalent to an RV64 helper. No task can admit itself or execute source; only the existing independent qualification and licensing process may admit production code. AMD64 recognition remains Group 2 only.

A batch is also limited to 10,000 distinct expanded tasks, because one artifact basename may match many paths. Exceeding that limit fails planning rather than returning a partial queue; use narrower exact-path selectors or split the batch. Repeated identical normalized selectors are expanded once, while the request count still includes duplicates. Exact-path aliases do not consume additional task slots for already planned paths.
