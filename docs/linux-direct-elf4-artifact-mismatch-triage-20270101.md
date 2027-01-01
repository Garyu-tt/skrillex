# Linux direct ELF4 artifact digest mismatch — triage record

Date: 2027-01-01  
Workflow: [Linux direct ELF4 runtime run 121](https://github.com/Garyu-tt/skrillex/actions/runs/53194796702)  
Observed on open PR: [#2197](https://github.com/Garyu-tt/skrillex/pull/2197)

## Observed failure

The `freestanding-profile14` job completed the three 2 MiB runtime builds, then exited during the artifact identity checks in the step **Build and inspect the standard and diagnostic 2 MiB runtimes**.

Observed output digests:

| Variant | Workflow-pinned digest | Built digest |
| --- | --- | --- |
| Standard | `70cfe0f3896bd819ea04165d2196bbe4f6db4b926559a72d920ac00c20a1511f` | `88811c2616b6a7adb21962a9ed10a94e5aa4a14b7aed4b4113f63cdf6ac6406d` |
| Progress | `f14742d0fb014d0a3486f9ed3d4cf4c3136b5c98a6f9d579dc34e2207a52ecb6` | `138d77fc6c6b42866bb9282e97cd6b9a742685cfb4159bfab42282c641348627` |
| Cache/MMU | `fc396a9f7adae01b340dcc32c765ae4bb3ac599532fc4bd2a507ca361226a90e` | `4e974f5d52700dc3cc6b59f8edfda2cccb8f2590ee1b1175cf17c953abf271ee` |

All three produced files passed the 2 MiB size check. The job stopped at the first standard digest equality assertion, before the later ELF symbol, relocation, entry-point, and runtime regression steps. Those later checks were skipped.

## What this proves — and does not prove

- The build scripts produced 2 MiB artifacts.
- The artifacts differ from the byte-for-byte identities pinned by the workflow.
- This run does **not** establish a runtime, ELF ABI, or QEMU execution failure: the workflow did not reach those checks.
- A linker RWX-segment warning was emitted for the cache/MMU variant; it was not the observed failing command in this run.

## Required follow-up

1. Reproduce the three builds from the exact candidate commit in a clean environment.
2. Compare the candidate diff against the last revision associated with the pinned digests; identify the exact source or toolchain input responsible for each changed byte stream.
3. Review ELF headers, section/program headers, symbol tables, relocations, undefined symbols, and the bounded runtime layout before changing any pinned digest.
4. If the new bytes are intentional and independently validated, update the manifest/workflow pins together with an explicit evidence record. Do not simply replace expected hashes to make CI green.
5. Re-run the full freestanding-profile14 job and the downstream report/CRC/input-ABI/reference-only regressions.

## Review boundary

This record is diagnostic only. It does not modify runtime code or accept the open PR. The current temporary repository instruction forbids using Sourcery or requesting its re-review; no such action is part of this triage.
