# Native09 dense-cache observations, opt-in

This candidate carries the aggregate observer from [PR1708](https://github.com/Garyu-tt/skrillex/pull/1708) onto the exact audited native09 source tree and extends it for the dense helper's two actual emitter calls. It changes no cache geometry, admission, replacement, guest CPU behavior, byte/permission checks or synchronization policy. It does not enable diagnostics in any existing runtime or default make target.

The baseline is published `df4adc4b074d9fbe96ec29cff298e11bec175c58`, tree `c96942e46fef49eeeed87a64275fe843457df393`. That public commit object was absent locally; local commit `121876038e85f651c1a943c30b6073a2d5aba3a6` has the exact same tree. The donor is the preserved PR1708 production delta as carried by `c198361296500425db22149a233aa51fa2b74516`. The pre-implementation live check found PR1708 draft/unmerged at head `18739fc8e9c2cd0acc86c1a1a177d2d647727bc5`, tree `ebab344958f34b7d10a5e95933355022b70e8ec9`. The read-only duplicate check and its bounded scope are recorded in `docs/evidence/p1-dense-cache-diagnostics-20261219/source-provenance.json`.

## Enabling and output

The existing compile-time option is `SKR_DIAGNOSTIC_FIXED_CACHE`. It must be applied to **all** translation units that consume `SkrX64RunResult` or `ReplayStatistics`; their additional fields are conditional. Use a new build directory. The tested CPU/profile selection is native09's five explicit CPU macros and dense-two-way geometry:

```
-DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT
-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED
-DSKR_DIAGNOSTIC_PROBE_AMD64_V1
-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_DENSE=1
```

The existing `--runtime-stats` callback prints one aggregate `fixed-cache-stats version=2` line paired with its ordinary runtime snapshot through `final`, `retired`, and `calls`. Its 28 counters and separate `overflow` bit add no guest bytes, PCs, seed values, per-block messages, clocks, callbacks or control channel. Without `--runtime-stats`, the additional line remains silent. This is a compiled candidate; it cannot be enabled in a running native09 binary.

## Counter contract

| Fields | Observation and unit |
| --- | --- |
| `lookups`, `hit_prefix`, `hit_full`, `misses` | One native non-system fixed-cache lookup decision. A lookup hit still precedes A-bit, data and native validation; it is not an executed cache hit. |
| `miss_empty`, `miss_pc`, `miss_span`, `miss_budget`, `miss_system`, `miss_bytes` | Exactly one reason for the selected replacement entry after a real lookup miss, in that priority order. Metadata checks suffice; no second guest read or byte comparison is introduced. These are not proven compulsory/capacity/conflict categories. |
| `prefix_skip_key`, `prefix_skip_tail`, `prefix_probes`, `prefix_matches`, `prefix_short`, `prefix_changed` | Per-way prefix eligibility/probe outcomes. Probes precede system-op decoding and are not a partition of lookup misses. |
| `full_fetches`, `full_fetch_short` | Native paged full-window fetches and the short subset, including paths that stop before a lookup decision. |
| `fetch_ad_commits`, `fetch_ad_retries` | Fetch A-bit update batches and their changed/refetch-short retry subset. They do not count individual page-table writes. |
| `lift_attempts`, `lift_failures` | Actual lifter calls in the observed native fixed-cache path, and failures. |
| `emit_attempts`, `emit_success`, `emit_failures` | **Logical block emissions.** A dense emission includes its optional overflow retry. Success is final emitter success, not execution or retirement. This previously ambiguous dense unit is explicit in version 2. |
| `emitter_calls` | Every actual call to `skr_aarch64_emit_machine` in the observed fixed-cache emission path. It includes both initial 4 KiB preflight and any second 64 KiB invocation, including failures. |
| `overflow_retries` | Actual second emitter invocations after the original dense helper accepts a 4 KiB `OUTPUT_TOO_SMALL` result within the existing 64 KiB ceiling. |
| `overflow_executions` | Entries into generated code larger than the 4 KiB cache slot, observed through the real native result's `execution.executed`. These executions are uncached. A later IR fault can still be counted; this is not guest retirement or a cache publication. |

Each unsigned counter saturates independently at `UINT64_MAX`; the diagnostic `overflow` bit is sticky and separate from ordinary replay accounting overflow. While it is clear, the runner emission path obeys `emitter_calls = emit_attempts + overflow_retries`, and `emit_attempts = emit_success + emit_failures`. After saturation, arithmetic partition identities must not be used.

Do not identify `native_blocks - cache_hits` with `misses`. Similarly, `overflow_executions` and `native_blocks` have different final-fault boundaries. Aggregate counts do not assign host time or identify a sampled kernel symbol as their cause. The earlier saved S35 sample in `keccakf_round` does not measure that function's overflow frequency.

## Focused qualification

The C fixture reuses PR1708's real MMU/native/reference controls. It preserves byte comparisons of guest code, data and page tables; architectural state, fault, retirement and executable-fetch parity; A-bit alias retry; selected-slot collisions; and explicit emitter/invocation failure recovery.

New controls use an actual lifted x86 block: nine `ADD RAX,1`, twenty `MOV ECX,imm32` (one two-halfword immediate), `MOV CX,AX`, `MOV ECX,EAX`, and a direct jump. Its 32 guest instructions emit exactly **4096 bytes** in the frozen source. One extra `MOV ECX,EAX` yields **4112 bytes**. Neither expected size is injected into the real emitter. The host checks first/last slot emission byte identity against the ordinary 64 KiB emitter and that every other arena byte is unchanged. A separate valid USIR program emits a required **74072 bytes**, proving refusal above the old ceiling before any arena write; it is not described as a liftable x86 block.

The completed AArch64 run additionally verifies exact-fit reuse, repeated uncached overflow execution, second-emitter-call refusal, native invocation refusal and subsequent regeneration. The refusal controls alone use explicit wrappers; all successful code is emitted and executed by the real implementation. The actual emitter wrapper count is checked against per-call diagnostic counts. Three new numeric-unit controls independently test replay accumulation, exact saturation and sticky overflow; old PR1708's separate 25-field numeric/reviewer follow-ups are not duplicated here.

`tests/check_x64_dense_cache_diagnostics.py` always uses the five CPU flags, dense geometry, fresh numerical libraries and a new output directory. In AArch64 mode it uses Cortex-A57 with the native09 target flags. It saves exact argv, exit status and stdout/stderr hashes, checks source and library stability, compares off/on outputs, and exercises actual CLI aggregate/silence plumbing. Its Python gates use explicit exceptions and remain active under `python -O`; C fixtures compile with `-UNDEBUG`.

Reproduce on a host with the existing cross toolchain, using a preserved native09 baseline checkout and new candidate/output directories:

```sh
python3 tests/check_x64_dense_cache_diagnostics.py \
  --baseline /absolute/path/to/unchanged/native09-source \
  --output /absolute/path/to/new/dense-observer-a57-01 \
  --mode aarch64 --cc /usr/bin/aarch64-linux-gnu-gcc-15 \
  --qemu /usr/bin/qemu-aarch64
```

The completed run used a new, exclusively created WSL attempt directory and a separate local clone of the canonical public baseline. The recorded baseline, candidate source and tool fingerprints were unchanged after qualification. The existing runtime09 build directory and live S35 experiment were not changed.

## Completed AArch64 qualification

The focused Cortex-A57/QEMU run passed **all 20 commands** on 2026-12-19. The recorded WSL owner started at 14:39:32 UTC and completed at 14:42:17 UTC (16:42:17 Kyiv), with wrapper exit status 0. The two synthetic CLI commands, `cli-plain` and `cli-stats`, each returned the expected status **3** after guest HLT; the other 18 commands returned 0. These are qualification command results, separate from the live S35 run.

The executed source-only tree is `bd8afd84e1f35be86e66fc74745d6c4ee9393efa`, produced by applying the 56,063-byte patch SHA256 `7edce13250c9a69061b314a38770f005fdd73f20b1fddc5490f0280717e4e4cd` to the native09 tree. The driver SHA256 is `11f332694fcab33a3564a0530a93b623772f6f8da7fc6f7200f26ee2e8504eb4`. This evidence follow-up changes no source or test file and preserves that patch and tree.

| Gate | Observed result |
| --- | --- |
| Off/on generated execution | Identical complete stdout/stderr across 34 fixture steps: 30 native/reference comparisons and four explicit host-failure/refusal controls. Both runs report 20 native synchronization calls. |
| Dense boundaries | Exact 4096-byte emission reused after its cold call; three 4112-byte executions remained uncached. The 74072-byte upper-ceiling refusal preserved the arena. |
| Failure recovery | Both overflow retry refusal and native invocation refusal retired zero instructions, followed by successful regeneration and execution. |
| New numeric units | All three added counters passed independent aggregation, `UINT64_MAX` saturation and sticky-overflow controls. This does not claim separate numeric vectors for all 28 fields. |
| CLI aggregation | Four paired runtime/diagnostic snapshots, version 2 and 28 counters. The final snapshot records 15,380 retired instructions and five calls. Plain/stats guest stdout is identical, and the plain invocation emits no diagnostic statistics. |
| Native09 profile | The dense fixture and CLI compile commands use the five CPU macros, dense two-way geometry and the A57/general-register/strict-alignment/freestanding target flags; fixtures also retain canonical-pair mode. The CLI applies the diagnostic ABI define consistently to its consumers. |
| Baseline and dependencies | Clean canonical native09 baseline, candidate index/source, fresh numerical library seals and before/after tool fingerprints remained unchanged. |

The CLI fixture's final aggregate has 11 emitter calls and zero overflow retries/executions. The separate C fixtures exercise nonzero overflow paths. These observations do not assign host time or explain the sampled Ubuntu workload.

### Four macro-absent AArch64 object pairs

The baseline and candidate objects were transferred and compared byte for byte with `SKR_DIAGNOSTIC_FIXED_CACHE` absent. All eight files are ELF64 little-endian AArch64 relocatable objects. Each pair has the following common size and SHA256; the retained `object-manifest.json` records both filenames.

| Pair | Bytes per object | Common SHA256 |
| --- | ---: | --- |
| Ordinary runner | 84,800 | `3b35f6938981f69b3678a73cc339457bdcebd8082de17040dd69d3392e3e2305` |
| Dense runner | 98,880 | `deebb78bbc07be5f44cf857cb320380d0a50872ad17aa067ad6c91d6cbba17e1` |
| Replay system | 13,120 | `d77d4635f114a3f84d9694ed83aac13ea2caa9b9fa2d9afe0d38057f04a5c6b7` |
| Replay output | 35,080 | `d796da02f832c3c9243605a6c9e483982f554466893363a874341e8f831cd244` |

### Evidence and review boundary

The curated record is in [`evidence/p1-dense-cache-diagnostics-20261219/aarch64-01/`](evidence/p1-dense-cache-diagnostics-20261219/aarch64-01/). Its `arm-01/result.json` has SHA256 `e9569c920291b1dab56668be7ee784d6b52a0513a65030c2ef18afe395ab5d6b` and records all 20 command argv/statuses and 40 raw stream hashes. The corresponding streams, owner/intent/completion, baseline/candidate/tool seals, transfer receipts and object manifest are retained without normalization. Compiled binaries, objects, object archives, original kernel bytes, transfer base64 and the separate wrapper-stage stream directory are omitted.

GCC, the consumed C++ compiler, archiver, QEMU and make matched the audited native09 tool pins. Git and Python were fingerprinted and remained stable; those two fingerprints were not part of the prior native09 pin set. The library and tool binary bytes were checked on the WSL host and are represented here by the recorded seals, rather than independently transferred binary copies.

Independent offline review passed against the exact ARM result, both transfer archives, all 40 raw command streams and all eight actual objects. It checked the 20 command contracts, 264 source hashes against the source-only tree and reviewed candidate, before/after seals, boundary/refusal/regeneration markers and strict CLI field/partition accounting. The receipt is `independent-review.json`, SHA256 `f2576d4ab106c7cc996abc0a8052b6f187c62401634d135267a1378c6978426b`. It explicitly distinguishes recorded owner absence and remote executable/library/tool seals from the actual object bytes rehashed locally.

A separate read-only application of the prepared Exoboot version-2 parser accepted the selected control and CLI streams, including exact markers, four adjacent aggregate snapshots, unique fields, unsigned bounds and accounting partitions. Its `exoboot-v2-parser-receipt.json` pins the validator function hashes and records no integrated runtime qualification. `files.json` seals the curated evidence files; its own file is excluded from that list.

Earlier host-01 and host-02 records remain unchanged. Host-02 passed 16 commands with the canonical-pair fixture profile, result SHA256 `233a74b220050be3e1c5a52f155c2d56abed9195dfad5640533d261d49535064`. The prior independent production-source review passed all seven changed production files; its sole CLI target-flag qualification was resolved before this AArch64 run. The historical driver alignment and each host attempt's actual driver remain recorded alongside those original results.

This qualifies the source controls and separately built synthetic CLI under AArch64 QEMU. It does not qualify a final integrated Exoboot runtime, physical diagnostic execution, a performance improvement, Ubuntu boot, KDE or guest graphics. The frozen native09 runtime and current S35 experiment remain outside this change.
