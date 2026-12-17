# Independent review: recovered media descriptor

Reviewer: separate Exoboot audit agent (`/root/exoboot_b130_audit`).
Decision: PASS for parser-only source integration; no blocking findings.
The reviewer did not author or modify these Skrillex source files.

The restored commits retain the original parser's length checks before marker
comparison, the 1,024-byte descriptor cap before scanning, and the 191-byte path
cap before copying with a terminator. Integer parsing checks bounds before
multiplication. The output is assigned only after all required fields and media
consistency have been validated; invalid and opaque inputs leave it unchanged.

V1 semantics match Exoboot's current machine draft writer/receiver conventions:
number bounds, no leading zeros, LF/CRLF and EOF handling, required fields, and
duplicate/unknown-key refusal. V2 does not alter `SKRHAND1`. Full-tree inspection
found callers only in the regression test; filesystem access and launch are not
introduced.

Makefile registration precedes `check` and `check-aarch64` target evaluation.
The existing B130 prerequisite lists remain present. Both new test recipes apply
`-UNDEBUG` after user flags so assertions cannot silently disappear in release
builds. ABI/layout/C++ and build-tool checks are additive.

Reviewed source SHA-256:

| File | SHA-256 |
| --- | --- |
| `include/skrillex/exoboot_machine_draft.h` | `48dd57442368b47952decea3b50fe7e610ce8c60c1ce339599ce84d96d440262` |
| `tests/exoboot_machine_draft_regression.c` | `e45f945bfd87f8ce55a846b95b855acaf1cff5fba7bd511ed25b1d1cb5e30822` |
| `Makefile` | `12b73a9ed88455156deed56533bafd58cc00bb4886916d4886ba57dc9999bd5c` |

The native and AArch64 receipts each record 6 valid, 51 invalid and 4 opaque
descriptor cases, 216 path rejections and 67,650 resource-limit combinations.
The host ASan/UBSan run passed with leak detection disabled because LeakSanitizer
does not work under this environment's ptrace. No leak-clean result is claimed.

Path validation remains syntactic. Checking existence, regular-file type,
symlinks, open modes and ownership belongs to the eventual media provider. This
review is not physical Ubuntu, installer, persistent-rootfs or cold-boot acceptance.
