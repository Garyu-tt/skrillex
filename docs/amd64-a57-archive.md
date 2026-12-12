# Verify an AMD64-only Cortex-A57 diagnostic archive

Compare the downloaded ZIP's SHA-256 and the source head against the exact
GitHub Actions run before using its object or relocation reports.
Use the AMD64-only `NOT-FIRMWARE` archive, not the similarly named mixed-core archive.

```sh
python3 tools/verify_preos_archive.py artifact.zip \
  --sha256 EXPECTED_ZIP_SHA256 --source-head EXPECTED_SOURCE_HEAD
```

The verifier does not extract files or run the object. It checks the outer
ZIP hash, every covered member, expected build metadata and the object's
AArch64 ELF64 relocatable header with no entry. Exit status 2 means the
archive was not verified. This is not a signature check, an authorization to
load firmware, a proof of target memory ownership, or a Switch result.

A pull-request run can build a synthetic merge commit rather than the source
branch tip. When the checked-out SHA is recorded separately in the CI run,
add `--built-commit EXPECTED_CHECKED_OUT_SHA` to pin that context as well.
The expected source head and expected built commit need not be equal.
