# Two disjoint dense cache banks, isolated opt-in experiment

The patch targets Skrillex commit `8725ef5df3d32e8d699586880e7f425cba21dd72`, tree `4296242fe3615e7777b647e2127fdd730509a739`. No runtime builder or boot profile selects this code. All guests here are small, synthetic AMD64 instruction sequences on the repository's in-memory paging fixture. No OS image, physical device, trace, guest application, network or live data is involved.

The [paired PC model](../p1-native18-xmessage-pc-20261221/README.md) suggested testing its mixed-first order. The [segmentation experiment](segmentation/README.md) illustrates why the physical stream and emission counts require their own checks.

## Reproduce

From this directory on x86-64 Linux, with an existing local Skrillex clone, GCC, GNU patch, AArch64 GNU cross compiler and qemu-aarch64 available, run

```sh
sha256sum --quiet -c SHA256SUMS
nice -n 19 taskset -c 2 bash verify.sh ../../..
```

The driver reads the exact Git tree, exports a narrow source subset into a fresh private replay directory and applies `reverse.patch` only there. It builds serially, never changes the checkout and retains the private outputs. It prints a checked result and compares against `result.json` if present. `flags.sh` contains the exact flags. Only `source/x64_run.c` among the linked project translation units uses the replacement helpers. The two profiles share the unmodified emitter, USIR, native execution, MMU and other support objects. The driver also compares the disabled two-way and four-way runner objects against their unmodified originals. It checks refusal of inconsistent flag combinations and runs an x86-64 UBSan metadata test. QEMU user-mode `-cpu cortex-a57` executes the generated AArch64 code via the original hosted test adapter.

## Policy and memory

`SKR_X64_FIXED_CACHE_SKEW_REVERSE=1` requires the existing dense hosted fixed two-way configuration. Both paged prefix lookup and full byte lookup call the same bank index helper. First choice is the two multiply/xor mix from the paired PC model modulo 768. Second choice is 768 plus the original `((pc >> 1) ^ (pc >> 7)) % 768`. A full comparison checks both candidate identities before considering replacement. Empty slots come first, then the lower 64-bit time. Successful hit execution and successful cache publication use the original touch sites. Nothing in the hash or age establishes identity or bypasses a guest fetch.

On tick exhaustion the private replacement state orders occupied slots with nonzero times by old age, discards stale ages on invalid slots, assigns ordered ranks and then touches the selected entry as newest. The scratch order array lives in the same leased arena. There is no allocation or added stack array in this path. This rare operation is quadratic over at most 1,536 entries. Forced tests cover a completely occupied reverse-ordered array, an invalidated slot, and a real prefix hit at the clock boundary.

| Arena bytes | Original | Reverse |
|---|---:|---:|
| 1,536 code slots × 4,096 | 6,291,456 | 6,291,456 |
| Uncached overflow | 65,536 | 65,536 |
| Existing entries | 1,683,456 | 1,683,456 |
| Replacement state | 768 | 15,368 |
| Used | 8,041,216 | 8,055,816 |
| Remaining of 8,388,608 | 347,392 | 332,792 |

The original leased raw mapping and permissions are unchanged. Replacement data increases by 14,600 bytes. Existing diagnostics that hard-code one replacement byte per set or contiguous colliding ways are specific to their original policy. They cannot be treated as skew-aware without separate changes.

## Measurements and counterexample

`workload.c` consumes the pinned `x64_native_fixed_cache_diagnostics.c` helpers up to their original main. The unchanged `run_pair` checks registers, flags, RIP, shadow, TSC, retirement, fault reporting, code, data and page tables against the USIR reference for each step. The linker wrapper counts actual emitter calls. Its increments are independently checked against the real per-call diagnostics, partition identities, native blocks, cache hits and adapter synchronization counter. One prefix case executes a one-instruction load. Its full comparison counterpart increments a register and ends at HLT. Each row represents 32 rounds **per path**. The two paths gave the same emission counts.

| Synthetic sequence | Calls per path | Original emissions | Reverse emissions |
|---|---:|---:|---:|
| Five PCs in one original set | 160 | 160 | 5 |
| Two alternating versions at one PC | 128 | 2 | 2 |
| Two versions at each of two PCs sharing a mixed index | 128 | 4 | 67 |
| Four control PCs | 128 | 4 | 4 |

The first case uses offsets 0, 1560, 3120, 4680 and 6240 from 0x50000000. They share stock set 512 but have distinct mixed indices. In the counterexample offsets 0 and 1040 both map to mixed index 418, with stock sets 512 and 256. Four versions compete for three physical choices. Fresh prefix bytes can reject a stale version yet find the other one. Empty or changed bytes are never counted as a hit unless the selected entry matches the required fresh bytes.

`prefix_candidates` sums prefix skips and actual prefix probes. It includes HLT probes in the full-path series and does not count later full-match tag tests. `execute_bytes` is the fixture's requested executable span count in bytes, including speculative fetches. Neither field is a wall-clock cost. Auxiliary controls cover alias A-bit retry, NX and data faults, exact 4,096-byte emission, uncached 4,112-byte retry, failure and regeneration, exclusivity and arena reset, plus a forced publication-context mismatch that requires synchronization without another emission. No claim is made about real multi-core migration, relative speed, X11 hit rates or a production build.
