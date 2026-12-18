# Host entropy loader gate — 18 December 2026

Source candidate: `c7d25478d7c3c7859158d108078f99aeb56aab17`.
Exact source tree: `986c44aa92bd006ed13213eef4ac3e4282d7c022`.
Parent: frozen integrated `d664a40d456fafca979ea6f6ea6b8cac2b570455`.

The candidate adds explicit `--rng-seed-host` for standard Linux
`SETUP_RNG_SEED` delivery. Protocol/capability, layout, source, transaction,
secret-handling and reuse contracts are in `docs/linux-host-rng-seed.md`.
No translator, guest kernel or package changes are included.

`receipt.json` binds changed source files, compiler and tested binaries.
`host/rng-final-*` preserve the final focused build/tests and sanitizer run;
`host/rng-compatibility-01.log` preserves unchanged CLI/budget and optional
Zstd/ELF controls. All passed. The latter also includes small translated
ELF controls reading the seed record's type/length in flat and profile-16
memory layouts. `host/rng-negative/` records a separate copy with only the
explicit scratch erase removed: the same unit test fails in `erased()` as
expected. Its core dumps were disabled, and no real host seed was requested
before that deliberate assertion.

`stock-kernel-capability.json` records a read-only inspection of the pinned
original Ubuntu kernel's header and `kernel_info`. The actual original
kernel was not run as part of this task. The CLI fixtures output only
record metadata; tests never serialize or hash real entropy. ASan/UBSan
ran with `detect_leaks=0`; no LeakSanitizer claim is made.

No ARM64 qualification, whole-guest consumption, TLS success, latency
improvement or physical result is asserted for this candidate. Active
physical S30 and network09 were not changed. No publication was performed.
