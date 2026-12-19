# MMX shifts/multiply qualification evidence

This packet records source `9a09d1d8d16ff7a30b3bb8964fd94b97899795e4` and the diagnostic original-MMX shift/multiply group. It does not advertise CPUID.MMX or claim physical-device execution.

Final result: PASS. The isolated WSL job completed 19 commands in 143.84 seconds with an unchanged donor. Its Intel native oracle matched 1,912,320 results, and each of the two diagnostic AArch64 profiles passed 49,042 reference and 49,042 generated native guest checks. The export contains 51 byte-verified files; archive SHA-256 is `d4cde8df4a4df3c69755bf0d9b732fecbbdec3d9a38b5a5831ef587678893cc1`.

- `source-freeze.json` binds 20 critical reviewed inputs and the measured corpus.
- `enum-compatibility.json` records preservation of all existing opcode values in three macro profiles.
- `host/` contains development history, final native/guest and integration runs, and ASan/UBSan output. `initial-build.stderr` is the retained pre-freeze unused-static-helper compile failure; later strict builds pass.
- `independent/` preserves the separate reviewer's 23 sealed artifacts, including the fresh O3 runs, 2,187-path assembly audit and source identities. Its manifest is retained byte for byte.
- `contract-audit/` preserves the independent base-source audit and the correction distinguishing reserved register-only prefixes from defined memory-form gaps.
- `transport/` contains exact baseline/candidate patches, the complete 124-input candidate closure, upload/launch receipts and scripts. The driver reconstructs selected complete build inputs; unrelated clone files are not asserted to match a full logical candidate tree.
- `arm/` contains the exact exported remote result files. The qualification uses QEMU AArch64 Cortex-A57 in WSL, with both reference and generated native guest paths. It is not a Switch hardware qualification.
- `verification/` contains verifier-negative-control records, including semantic corruptions after resealing an isolated copy.

Run `python3 verify.py` for historical evidence consistency and `python3 -O verify.py --strict-source` to additionally require that the current checkout matches all qualified candidate inputs. Verification uses explicit checks that remain active under optimized Python. The top-level manifest seals every packet file except itself. `.gitattributes` preserves raw streams and Windows receipt bytes without line-ending conversion. Build outputs, object files and executables are excluded.

The checks establish reproducible source identities and result integrity. They do not authenticate records against a party able to rewrite both the verifier and the records. Later source integration requires new builds; a historical PASS is not a substitute for validating changed source.
