# Skrillex factory R112 — immutable source archive

This archival branch preserves the exact local Git history, not a replacement of `codex/linux-system-next`. The complete original Git bundle is included. Source and runtime have unrelated Git roots and distinct license closures. Do not merge this branch into Exoboot or the runtime.

Restore (from the archive directory):

```sh
printf '%s  %s\n' '5cde2e46c64a629be6c3103fdeb28a003613682437cdd1874d53dff5ef63a275' factory-r112.bundle | sha256sum -c -
git clone -b archive/factory-r112 factory-r112.bundle restored-factory
git -C restored-factory rev-parse HEAD HEAD^{tree}
```

Expected source commit: `567c998f44ff941c808209554d5f84cabe04dff1`; expected tree: `fed5727a8e8477ba90d0915e06aa70c488610bba`. The source bundle preserves 123 commits. The included coverage and shift receipts are historical evidence, not a fresh execution of their tests or permission to import GPLv3 code into GPLv2-only Exoboot. The full untracked witness database and binaries remain on the lab host. RV64 helper coverage is 1016/1131, not AMD64 ISA coverage. For immediate AMD64 shifts the R61 receipt records 1344 model-proven templates; R62 supplies bounded kernel parity receipts. Before runtime admission compare source semantics hashes and qualify on the exact production runtime, including hardware oracle, AArch64, and GPLv2 dependency closure.
