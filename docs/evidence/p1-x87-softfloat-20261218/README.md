# ext80 qualification evidence

`manifest.json` seals every regular file in this directory except itself. The verifier rejects unlisted files, symbolic links, changed sizes or digests, inconsistent command streams, false success codes, wrong corpora, source identity substitutions and broken transfer identities. It uses explicit checks that remain active under Python `-O`.

| Directory / file | Origin and boundary |
| --- | --- |
| `source-freeze.json`, `qualify.py` | Original 90-file closure for commit `05d1562cb052a3b69899bf9264a35e9957112251`; recorded bounded qualification script |
| `host/` | AMD hardware oracle, ASan/UBSan, shared foundation, exception vectors and freestanding archive inspection |
| `arm/` | Complete 54-file remote export; Intel hardware oracle, cross-built AArch64/QEMU corpus, isolated driver, extraction and launch records |
| `transfer/` | Chunk-transfer receipts, remote payload/driver hash readback and the exported archive inventory; binary/base64 payloads are omitted because all qualified source files are already tracked in Git |
| `independent/` | Byte-preserved independent reviewer packet, including its own 22-file seal, fresh O3 runs, all-CW ABI controls, upstream Git blob verification and optimized assembly audit |
| `integration/` | Original and integrated Makefiles, source patch, 90-input delta, native integration oracle, actual GitHub base readback and local Git tree identities |
| `verification/` | Negative-control driver, 14 rejected isolated copies and their raw stdout/stderr; seven mutations under normal Python and `-O` |

All final qualification commands returned their recorded expected status. `wrong-corpus` deliberately returned 1 and must remain a failure. The seven evidence mutations include two resealed result corruptions and a resealed reviewer source substitution; checking only outer SHA-256 files would not reject those semantic contradictions.

The ARM source directory was new and owned by this task. It contained only the frozen closure, with no donor clone or donor mutations. WMI launched process 19784 at `2026-12-18T18:48:56.7282950Z`; the driver completed in 19.981 seconds. No Switch, serial device, USB operation, network reconfiguration or WSL shutdown was part of this qualification. The transport's PowerShell CLIXML progress messages are retained in the transport envelopes; the actual driver and validation stderr streams are empty.

The historical code freeze and the publication base are distinct identities. Only the common Makefile changed when the same source patch was placed on the newer continuation base. The verifier binds the original reviewer and ARM inputs to the original freeze, and the integration run to the publication freeze. `--strict-source` additionally checks the latter against the current checkout. The default mode verifies the historical package and current pinned vendor provenance, without pretending a later unrelated Makefile is the original qualified one.

The package proves recorded numerical behavior and integrity. It does not certify complete x87 guest decoding, universal AMD/Intel memory-fault ordering, physical Switch execution or CPUID.FPU readiness. See [the scope document](../../P1-X87-SOFTFLOAT-20261218.md) and [remaining coverage map](../../P1-X87-COVERAGE-20261218.md).
