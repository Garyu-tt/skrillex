# PR1708 applicability to native04/native05

Source-only audit; no running process, equipment, package, guest input or
production source was changed. No new runtime experiment or benchmark ran.
The compact machine-readable receipt is [source-audit.json](source-audit.json).

## Finding

[PR1708](https://github.com/Garyu-tt/skrillex/pull/1708) already provides the
required aggregate lookup-reason and emission counters. Read-only Git fetch
verified head `18739fc8e9c2cd0acc86c1a1a177d2d647727bc5` and preserved local
`e64f4d0c74ff50f12ddc5a46d696ea9ac331fe2a` have the identical tree
`ebab344958f34b7d10a5e95933355022b70e8ec9`. All six production source seals
in its existing qualification packet still match.

The observer requires **compile-time `SKR_DIAGNOSTIC_FIXED_CACHE`** and the
existing runtime `--runtime-stats` flag. Native04 and native05 contain no
observer source/macro, so neither binary can enable these counters live.
Arguments are parsed once; no signal, file or environment toggle is provided.

| Sealed runtime | Published source | Source tree | Runtime SHA256 prefix |
| --- | --- | --- | --- |
| native04 / current S33 | `b3a033fa20ade974e2ad7276a0cd155670b989cc` | `bb04096c8d3f56e8f28767d70463ab4d6754a1c3` | `81d08ef45a43aba9` |
| native05 / future package | `c6e936090dc7676cd1d82a3ee2c4057ddb241b93` | `b2d7cef0308d80d9006dae30a287694100a0ca99` | `801b089f31d9577c` |

Both receipts select two-way, 128 slots, 64 KiB/slot and an 8 MiB arena.
Full identities and receipt hashes are preserved in the JSON. Existing
`--progress`/`--runtime-stats` already give interval-end guest RIPs; the native
sync adapter also prints its existing coarse synchronization count. These
observations remain useful for phase correlation, not per-PC miss attribution.

Root supplied 1,261,666,775 retired instructions, 608,476,072 executed native
blocks and 242,281,052 reused executions over approximately 2,612 seconds.
That is 39.8177% executed reuse and 366,195,020 non-reused native executions,
approximately 483,027 guest instructions/second. These values do not identify
miss causes or measure the fraction of host time spent emitting code.

## Exact next measurement path

Use the existing PR implementation in a future frozen build. Preserve the
current two-way geometry, CPU feature profile, inputs, clock mode and launch
arguments; adding the observer is sufficient for the first diagnostic sample.
Define the macro consistently for every translation unit consuming
`SkrX64RunResult` or `ReplayStatistics`: it changes their conditional layout.
Use a fresh build directory, not objects from native04/native05.

The pinned native05 builder is
`tools/p1/build_integrated_native_runtime_v2.py`, SHA256
`b66186950c0fa22eb79c13d9b1d181fa8c6f56ada8a6819e1e0249ca73dc71c7`.
It currently has no observer option. It constructs `REPLAY_CPU_FLAGS` from the
five experimental CPU flags plus cache geometry, then compiles the integrated
CPU/replay sources together. A future explicit builder option should append
the observer define there and record it plus its focused gate in the manifest.
An unrecorded environment override is not the audited packaging path.

Keep `--runtime-stats --progress=4000000`. Each existing callback then adds
`fixed-cache-stats version=1` with aligned `retired`, `calls`, 25 saturating
counters and `overflow`. Join to the existing runtime-statistics RIP by
`retired,calls`, and analyze counter deltas between matched guest phases.
This needs no additional clock reads, MMU probes or per-block logging.

Start with `miss_empty/pc/span/budget/system/bytes`, prefix fallback causes,
A-bit refetch retries and actual `emit_attempts/success/failures`. A lookup
hit precedes A-bit/data/native validation; it is not an executed hit.
`miss_pc` describes the chosen replacement slot, not proof of conflict versus
capacity. Prefix probes are per-way and also cover system-decode paths.
The PR has no per-PC histogram; interval-end RIPs cannot attribute every miss.

Do not substitute the existing `SKR_LINUX_DIRECT_PROGRESS` loop observer:
`replay_system.c` does not install it, and `execute_stos_page` explicitly
disables batching when that callback is present. Wiring it in would change
the execution policy during the measurement. Collect aggregate reasons first;
only a demonstrated remaining question could justify bounded per-PC sampling.

## Compatibility and gates

Temporary-index `git apply --cached --check` of the existing production/test
delta passes against native04 (`e044371`), native05 (`23217fd`) and current
root `6989c52`. No working tree source was modified. Against clock candidate
`ce3d34e`, only the `replay.c` context following `show_statistics` conflicts:
place its existing nine-line counter print inside that function, before the
new host-clock helpers. The actual additions are independent. No semantic
combined-build qualification is inferred from this textual check.

The preserved PR qualification records 24 steps in direct/two-way × off/on,
native/reference state/fault/memory parity, identical off/on sync/output,
numeric overflow controls and real CLI aggregation. Six source seals and the
independent qualification receipt were checked here; the tests were not rerun.
The reusable driver is `tests/check_x64_fixed_cache_diagnostics.py` with
`--source`, fresh `--output`, and optional `--baseline` for default-object parity.
Its compiler flags are explicit and do **not** inherit the five experimental
CPU flags. A new integrated profile must therefore qualify the existing
two-way off/on control source with those flags and both SoftFloat libraries,
alongside the existing numeric/CLI checks. No broad numerical matrix is needed.

The separate SSE/clock AArch64 qualification lane was informed of the textual
overlap; this observer is not being added to its active candidate. The physical
S33 continuation remains owned by root. No cache-policy rewrite, clock change,
new boot, or hardware speed claim is part of this audit.
