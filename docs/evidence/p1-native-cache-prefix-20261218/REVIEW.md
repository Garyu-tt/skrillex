# Independent native fixed cache prefix review

Reviewer: `exoboot_recovery`, 2026-12-18. Product tree was read only throughout this review. The independent regression below was supplied to the owning agent for integration. Exact reviewed source hashes and local syntax result are in `review.json`.

## Decision

No blocking production defect found in `x64_run.c` SHA-256 `625203802fd00639166933e2e5c34bd633cef4709793abcc991025770a9f93da` and `x64_native_fixed_cache.h` SHA-256 `63a0c318e9f4fbce8feb68efb39ff8b5c38d49f41693731181411445d960a9ec` against base `438e188c5f18d78c90974e969407e9027626b973`.

One specific missing regression was identified: the existing `verify_executable_leaf_alias` is a cold RET-to-JRCXZ case and cannot exercise a previously selected `prefix_entry`. The independent warm ADD-to-AND case closes that path when its native and reference execution passes. The expanded native/reference prefix suite now passes in both direct and two-way modes. A targeted mutant that skips post-A refetch for a selected prefix fails at rflags parity, detecting stale ADD execution.

## Why the fast path preserves the reviewed semantics

| Area | Finding |
| --- | --- |
| Block ending | Direct branch, conditional branch, return, a single memory instruction, and an instruction-limited block are determined by consumed bytes with a compatible budget. `MEMORY_BOUNDARY`, `UNSUPPORTED` and `INPUT_END` still require the complete-window path because they depend on lookahead or span length. This matches the lifter's stopping logic. |
| Cache identity | Full virtual PC, system profile, instruction count and budget remain checked. Shadow forces a one-instruction limit before probing. Cached native metadata does not replace a page walk or identify code by physical frame/hash alone. |
| Fresh permissions | Every successful prefix probe walks the current page tables with execute access and current CPL/MMU controls, then compares fresh RAM bytes. Page tables and instruction fetches use RAM-only reads, so a failed speculative candidate does not call an MMIO device. |
| Short fetch and NX | Failed/incomplete prefixes take the original full fetch. The fault object is reset before fallback, so an earlier way's failed probe cannot supply the subsequent fault report. A successful consumed prefix need not read an unconsumed page. No speculative fetch commits A bits. |
| A-bit mutation | `stage_fetch_ad` is still applied to consumed bytes. When updates exist, the fresh execute walk and comparison occur before system execution, data staging or native effects. A changed mapping, revoked permission or changed code restarts the loop. Restricting the comparison to a valid self-contained ending is sufficient. |
| System decode | Skipping the system decoder requires a valid cached non-system lift whose complete consumed bytes still match. The decoder cannot change its first instruction interpretation using bytes after that complete instruction. The cache's system-profile bit is still matched. |
| Guest effects | No data operand or MMIO callback runs during prefix selection. Data validation, A/D staging, native execution and store commit remain on the existing path after code revalidation. |
| Two-way selection | Set/index calculation agrees with the existing selector and native slot offset. Two entries for the same PC may cause two short probes; that is an expected cost, not a stale execution. |
| Ownership | The prefix path is confined to paged native execution under the existing fixed-arena lease/session. The compile-time contract requires borrowed native mode. Default owning-cache and reference execution retain their prior paths. |

## Independent regression

`warm_executable_alias.c` uses the real production paging fixtures. It first warms a five-byte `ADD EAX,imm32` block in ordinary executable RAM. It then maps the same virtual PC onto an executable alias of the leaf page-table page. Its first five bytes match the warm block while the leaf A bit is clear. Committing A changes the first byte from `05` (ADD) to `25` (AND).

Correct behavior is one retired AND, no stale ADD cache hit, reference/native parity in registers, flags and memory, then a later hit on the AND block. The test checks the newly chosen opcode and full leaf value as well as a result that distinguishes ADD from AND. It does not mock the MMU or native emitter.

The final hit may read five bytes in direct mode and ten in two-way mode because the latter can retain the old ADD in the first way. The standalone case accounts for both. The initial warm hit must read exactly five bytes.

The local strict C syntax check passes. The owning agent executed real AArch64 generated code under QEMU in both direct and two-way modes; both expanded prefix suites exited 0. I inspected the raw results, verified their stdout/stderr hashes and matched the two production source hashes. The temporary mutant compiled successfully and terminated with signal 6 at `pair->state.rflags == reference_state.rflags`. This is a negative control for the critical refetch, not an ordinary failure of the candidate.

Raw receipt: `docs/evidence/p1-native-cache-prefix-20261218/qualification.json`, SHA-256 `689f8d99170d2edcec405648e5e4a8327bef9f3f25b38ac0d3f78d2ee73a18cc`; phase `review-validation`. Full commands, timings and logs are embedded there. The runtime execution was performed by the owning agent; this reviewer independently checked the receipt.

## Bounds of this review

This verifies the supplied implementation against the runner's existing sequential guest execution contract. It does not establish a new concurrent guest-RAM mutation model or multiple physical CPUs executing one virtual CPU. Host QEMU timing and reduced requested executable bytes are component observations; they do not prove a Switch wall-clock speedup, KDE boot, graphics acceleration or USB behavior.
