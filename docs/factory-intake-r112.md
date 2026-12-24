# Factory intake R112

The local factory and the production AMD64 system runtime have unrelated Git roots. This intake is intentionally evidence-only: never compile, import, execute or relabel archived GPLv3 source within the GPLv2 production closure.

Before implementing another missing opcode, run the intake lookup against the pinned archive. A match is a candidate route, **not** an admitted implementation. Immediate Group 2 shifts/rotates already have 1344 model-proven templates in R61 and bounded parity evidence in R62. PR #147 and #266 are existing source candidates on GPLv3 lines. Do not blindly cherry-pick them. Both USIR and AArch64 emitter hashes differ from the R61 proof receipt on the qualified production baseline.

Next admission work:
1. Export a neutral instruction-effect contract and independent hardware witness from the factory. Verify its provenance and redistribution rights independently of the generator.
2. Map the contract to the production USIR ABI. Re-run x86 reference and AArch64 native qualification for the exact runtime revision, including all defined flags, narrow register aliases, masked counts and rejection cases.
3. Require a compatible license and dependency closure before any linked code is admitted. For incompatible third-party helpers keep a separate-process boundary or choose a separately licensed implementation.
4. Pin only accepted runtime commits in Exoboot and replay the same kernel hash. Do not equate RV64 bounded helper coverage with AMD64 or guest boot.

Run: `python3 tools/factory_intake.py --archive PATH_TO_ARCHIVE_DIRECTORY --opcode '66 c1 eb 04'`.

Each family must declare a nonempty scope, which is returned in the intake report alongside its admission reason. This is the beginning of a shared, versioned candidate catalog; no production opcode support is changed.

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

The verified bare repository supplies all tracked paths via NUL-delimited Git tree enumeration. Exact path or basename matches are source candidates only, including any duplicate basenames. Only regular tracked blobs are candidates: symbolic links and submodule gitlinks remain counted in the inventory but are not archived source files. This search is architecture-independent; it does not load source code, infer semantic equivalence or confer licensing approval. CI checks discovery of the archived shift header alongside an exact RV64 helper query.
