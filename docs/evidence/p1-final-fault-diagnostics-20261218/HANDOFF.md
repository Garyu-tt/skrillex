# Bounded final-fault diagnostics

Base: `759b8317eb3dcc845eb45fab706a96aee5e33773`. Isolated branch: `fix/replay-final-fault-context-20261218`.

## Change and motivation

S33 stopped at original `__put_user_8` after the kernel announced /init. Its host-RNG policy suppressed the existing fault-state report, while `--code-fingerprint` accepted only unsupported-instruction stops. Consequently the final PF-active/frame and delivery context was unavailable.

The explicit fingerprint option now accepts page, interrupt/segment and memory fault stops. It emits the existing fingerprint plus one raw executable-code line of at most 15 bytes, stopping at inaccessible code or address wrap. No stack/operand data is read. The existing six-line captured-state report also runs for this explicit option with host RNG enabled. RBP is added beside RSP. All other existing fields retain their labels: CS/SS, RIP/RFLAGS, PF-active/return RSP, CR2/CR3/CR4/controls, MMU fault/error, IDTR/GDTR/TR, raw last interrupt result and final-slice counters.

Unsupported-stop fingerprint output remains hash-only. General GPR/XMM/operand logging keeps its previous host-RNG gate. Accounting failures suppress this optional report. All added work occurs after execution ends; no execution, architectural state, guest memory, MMIO, timer or page-table A/D changes are introduced.

## Validation completed

- Host fixture: `linux-replay-fault-report` passes independent/distinct field values, active PF versus delivery failure, all fault statuses, complete status filtering and byte-for-byte captured-state/result immutability.
- Host fixture: `linux-replay-code-fingerprint` passes unchanged unknown-opcode output, exact original Ubuntu `__put_user_8` bytes, all three new fault statuses, partial/NX/supervisor/MMIO/unmapped page boundaries, first-byte failure, final control overrides, and memory/table/state immutability with zero MMIO callbacks.
- Both fixtures additionally pass with all five experimental CPU macros applied consistently.
- The real CLI/translated synthetic guest test passes both RAM layouts with host RNG and with/without the explicit option. A store to an absent PML4 range triggers delivery failure and produces the requested final context only when opted in. Public entropy deliberately held in RAX/RCX/RSI is absent from output. Existing default, unsupported, provider-failure and flag-refusal controls still pass.
- All controls are bounded fixtures; no stock boot or hardware experiment was run.

Full logs are under `/workspace/scratch/2c4a84bc3181/final-fault-validation`. The first CLI experiment selected 1 GiB, which was not an absent page in both layouts; that test-fixture error is retained in the first log. The corrected fixed 64 TiB absent-PML4 address passes. Production reporting code required no change for that correction.

There is no cross compiler or qemu-aarch64 in this executor, so this lane makes no new AArch64/physical claim. Existing registered targets `$BUILD_DIR/aarch64/linux-replay-fault-report` and `.../linux-replay-code-fingerprint` are the bounded AArch64 gates for the next integrated builder. The CLI gate is `tests/linux_replay_rng_seed_cli.py` with normal, public-seed fixture, and host-measure wrappers.

## Integration boundary

SSE lane owns the separate retirement-based PF continuation fix and its new public-state field. The dependent follow-up from integration `d593b58` now reports `pf-no-progress` independently of `pf-active`; the host fault-report target passes both active-context values (with/without progress) and the inactive state. The existing CLI assertion is adjusted to expect the explicit zero on failed delivery. No CPU implementation or entropy gate is changed. This follow-up ran only the requested host report target; the integrated builder owns later AArch64/CLI checks. See `progress-field-validation.json` for exact source/log seals. Rebuild all state users from one source/profile; do not mix headers or old binaries. No cache-observer changes are included here.
