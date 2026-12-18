# Independent AArch64 qualification of memory NOT

The complete `x64-system-mmu-controls` regression passed both its USIR and native
AArch64 paths under `qemu-aarch64 -cpu cortex-a57`. This includes the new
OpenSSL memory NOT cases and the existing system-MMU, arithmetic, page fault,
RAM transaction and interrupt controls. No physical device or Linux guest was
started for this qualification.

| Item | Exact identity |
| --- | --- |
| Target source commit | `3064ba3c292bec20dceec5d7f9ea90e1c4038067` |
| Target source tree | `6a7bfaead905fd9a577123604d617513dada64e8` |
| AArch64 test binary | 1,050,392 bytes |
| Binary SHA-256 | `56997ef2616196de0abc49d34accad4952f3bb86b25b34ae4373c40b35008f46` |
| Compiler | Existing `/usr/bin/aarch64-linux-gnu-gcc`, GCC 15.2 |
| Compiler SHA-256 | `50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603` |
| Raw evidence archive | 36,489 bytes, 48 regular files |
| Archive SHA-256 | `489473e8993aaf0fa1fb16465d5fa808c3ec00ad2dc84fd7862d2b0cc7a2ffb2` |

## Source provenance

The fresh WSL build directory borrows Git objects from the preserved runner
checkout at `790ff4938571f2befafb3424059a5637decc2fb0`. It applies a small patch
that makes the compilation inputs byte-identical to target commit `3064ba3`.
Its Git HEAD remains the donor commit, with the six explicitly recorded files
modified. **This is an exact compilation-input qualification, not a claim that
the entire checkout has target HEAD or target tree.**

The pinned manifest checks 57 files, including all 17 translation units and the
target Makefile. A second check runs the same AArch64 compiler's dependency
preprocessor. All 35 actual transitive project dependencies match the target
commit byte for byte; the exporter independently rechecked those hashes against
the target Git objects. The exact make command is also compared before build.
Both the preserved original checkout and donor checkout are unchanged.

The raw `p1-memory-not-native-a6a743-v2/native-result.json` records compiler,
QEMU, libc archive and binary identities, commands, durations, source manifest,
actual dependencies and the final result. Separate stdout/stderr files retain
the complete build, ELF headers, dependency output and test output. The test
stderr is empty. `independent-source-review.json` records the separate read-only
review of the 19-line production change.

## Reproduction

From a clean checkout of the target commit with the pinned compiler installed:

```sh
make build/aarch64/x64-system-mmu-controls CROSS_CC=/usr/bin/aarch64-linux-gnu-gcc
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-mmu-controls
```

The saved `build_memory_not.py` also reproduces the original donor-plus-patch
transport route. Run it in a fresh task directory beside the preserved donor,
with its matching `closure.patch` and `closure-manifest.json`; it refuses to
overwrite a prior completed attempt. No system package install is performed.

## Preserved preflight failure

Attempt v1 stopped before compiling: GCC spelled a dependency
`tests/../source/x64_lift_internal.h`, while the manifest uses
`source/x64_lift_internal.h`. Attempt v2 normalizes that relative path before
the same strict hash check. The complete v1 logs and source recipe are retained;
this failure was in the qualification harness, not a translator test failure.

The original target qword from the actual OpenSSL stop is still unknown. The
regression's memory operands remain explicitly synthetic. These native tests
do not establish HTTPS completion, a stock Linux boot or execution of this
candidate on the physical Switch.
