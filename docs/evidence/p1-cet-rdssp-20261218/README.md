# CET-disabled RDSSPD/Q qualification — 2026-12-18

Base commit: `669e8794244d4a866494cceac4586bd5105a9c0b`, tree
`16d9ada8e6370d6f64acf3cd99b24a4feca0ae31`.
The only production change is the decoder branch in `source/x64_lift.c`.
The exact changed source/Makefile/test identities are in
`arm-transfer-manifest.json`; `manifest.json` hashes the complete evidence
set except itself.

## Results

| Check | Result | Receipt |
| --- | --- | --- |
| Unchanged base + exact original loader tail | Exit 3, 1 retired, F3 unsupported, saved-SSP sentinel unchanged | `before-result.json`, `before-witness.stdout` |
| Fixed default host, loader witness and full matrix | PASS, tail retires 5 and returns correctly | `after-result.json`, `after-*.stdout` |
| Diagnostic OS-XMM profile, ASan/UBSan | PASS, no sanitizer diagnostic; leak detection disabled | `sanitized-result.json`, `sanitized-run.*` |
| Cortex-A57 AArch64, reference and native mode | PASS for both, source hashes unchanged | `aarch64/qualification.json`, `aarch64/run.stdout` |
| Native x86-64 hardware oracle | PASS, 136 cases; shadow-stack-disabled probe, no CET state change | `native-oracle-result.json`, `native_rdssp_oracle.c` |
| Existing x64-lift and x64-system-cpuid controls | PASS | `related-result.json` |
| Independent source and Intel ISA review | No blocking finding; no duplicate test or physical calls | `independent-REVIEW.md`, `independent-review.json` |

The instruction matrix covers 136 encodings and 544 CPL/flag combinations
per mode, plus public-USIR preservation, truncation, refused encodings,
CPUID/CR4 profile guards and the stock tail. ARM64 runs both execution modes;
the host native-instruction oracle is separate from the translated tests.
QEMU AArch64 qualification is not a Nintendo Switch result.

Selected binaries:

| Build | SHA256 |
| --- | --- |
| Before host | `2f1a3095708be7d165ed388da9cde35138511b133b2fb225d204349791a0ff2c` |
| After host | `dd2e702359b55f31b4931e6332607dfcd11ca3568bbb6c44c998efa8c59e59aa` |
| Diagnostic sanitizer | `15e40425506fe0d16317ef5ea71828a7a0204d8ee941eea404d0a8f701581bb5` |
| AArch64 | `726d3e47c7dc5fa1b09052ba56d2436305fb0d8d22abbefe2039de841e901a94` |
| Native x86-64 oracle | `6922a3dd9bbc06170ba61de12fa950c4c2d709cfbef69d495f30851c147b8fe2` |

## Original bytes and current limits

`original-ld-neighborhood.bin` is a 96-byte static excerpt from the unchanged
Ubuntu loader, with identity, extraction offset and 15-byte candidate hash in
`static-source.json`. The excerpt begins inside an instruction; the corrected
disassembly starts at `0x26021`. The first unaligned disassembly is retained
with an explicit filename. The exact test tail starts at `0x26051`; its
RDSSPQ is at `0x26053`.

The preceding full stock run did not contain the new fingerprint option, so
the F3 report alone does not establish this ELF mapping. The independent
fresh stock run stays frozen on the base without this fix until it ends
naturally or reaches its recorded limit. No full guest success, userspace
completion or frame claim is made by this evidence.

## Reproducibility and retained intermediate failures

The dedicated Makefile target and documented commands are in
[`docs/cet-disabled-rdssp.md`](../../cet-disabled-rdssp.md).
To reproduce the before control, use a separate checkout of the base and
apply only the new regression and its Makefile entries, leaving the decoder
unchanged. `--stock-witness` intentionally returns 3 for the unsupported stop.

The first fixture build used a nonexistent `usir_program_destroy` name. Its
compiler output is retained as `fixture-api-error-before-*`; the fixture was
corrected to the actual `usir_program_free` API before before/after execution.
This was a test-construction error, not a production failure.

`arm-driver.py` applies the exact three-file patch in its own clean clone,
verifies all hashes before building, and records the compiler/QEMU versions.
`arm-transfer.base64` preserves that small transfer package. A detached WSL
attempt produced no stage files or qualification result; the process was
absent when inspected. The empty original logs and `arm-initial-launch.json`
are retained without assigning a cause. Direct foreground invocation then
completed in approximately 11 seconds, with a successful clean-base check,
build and both execution modes.

No kernel, initrd, guest libc or loader file was edited, and no secret seed
or real guest register contents are included. The witness registers and
memory values in this directory are synthetic fixtures.
