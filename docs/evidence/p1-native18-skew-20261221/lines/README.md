# Paired synchronization ranges for the two dense cache policies

This offline experiment instruments the synthetic workload in the parent directory. It links the original runner and the isolated reverse patch against the same AArch64 emitter. The hosted adapter runs generated code under QEMU user-mode Cortex-A57. It touches no guest image or device and installs no runtime changes.

## Measurements

Original to reverse, per path. Every sequence begins with a fresh lease. The two profiles gave the following complete measurements.

| Path | Sequence | Syncs | Bytes | Line visits | Distinct lines | Revisits |
|---|---|---:|---:|---:|---:|---:|
| prefix | stock conflict | 160 -> 5 | 32,000 -> 1,000 | 640 -> 20 | 8 -> 20 | 632 -> 0 |
| prefix | mixed conflict | 4 -> 67 | 800 -> 13,400 | 16 -> 268 | 16 -> 12 | 0 -> 256 |
| prefix | same pc versions | 2 -> 2 | 400 -> 400 | 8 -> 8 | 8 -> 8 | 0 -> 0 |
| prefix | control | 4 -> 4 | 800 -> 800 | 16 -> 16 | 16 -> 16 | 0 -> 0 |
| full | stock conflict | 160 -> 5 | 65,280 -> 2,040 | 1,120 -> 35 | 14 -> 35 | 1,106 -> 0 |
| full | mixed conflict | 4 -> 67 | 1,632 -> 27,336 | 28 -> 469 | 28 -> 21 | 0 -> 448 |
| full | same pc versions | 2 -> 2 | 816 -> 816 | 14 -> 14 | 14 -> 14 | 0 -> 0 |
| full | control | 4 -> 4 | 1,632 -> 1,632 | 28 -> 28 | 28 -> 28 | 0 -> 0 |

The five colliding PCs save 155 synchronizations per path. The conflicting mixed-index pair with two versions each costs 63 additional synchronizations per path. The controls retain the original counts. Pooling these synthetic workloads would assign an arbitrary weight to the regression.

The separate boundary controls request one 4,096-byte body and five 4,112-byte bodies, for 24,656 bytes and 389 line visits per cache. The forced publication-context mismatch synchronizes 200 bytes on four lines with no new emission. Both builds agree.

## What the counters mean

Each profile executes 32 rounds of four sequences on each of two paths, 1,088 calls overall per build. Prefix cases execute a single memory load. Full cases increment a register then halt. Each step retains the previously published reference checks for integer state, flags, RIP, shadow, TSC, retirement, fault fields, page tables, data and code. The instrumented stdout must match the uninstrumented workload byte for byte within a policy. All eight aggregate rows per policy must reproduce the published counts, including the requested executable spans.

The [range patch](../../p1-sync-ranges-20261220/README.md) records completed full synchronizations after the existing clear-cache operation. The overlay samples successive counter differences. It independently checks the requested byte count against the linker wrapper for the actual native invocation and uses its slot to compute address coverage. No generated code is exported. A shared emission at the same path, case and invocation must have equal length in both builds. Paired arrays in the JSON are full synchronizations, requested bytes and line visits per cache. The saved column counts original-only emissions and the lost column reverse-only emissions. Ordinary same-context hits still require the existing ISB.

The 64-byte line width is an explicit model for each cache, applied to aligned 4 KiB slots. A visit is one line spanned by a request. Count data and instruction ranges separately. For a sequence starting with an empty arena the distinct range of each slot is the longest synchronized prefix. Revisits include writes of different code to a reused address. None implies that a synchronization was redundant. Overflow and forced processing-element mismatch controls are outside the paired sequences. Final totals must equal the pre-sequence counts plus the measured deltas, with no saturation or invalid records.

## Replay

From this directory on Linux with Python 3, Git, GNU patch, AArch64 cross GCC and static libc, and qemu-aarch64, select one allowed CPU and an unused temporary path. The path must not exist. Source inputs come from the specified local checkout. The driver reads the Native18 Git tree, checks receipt hashes and builds sequentially under the temporary directory. The private products remain there. The captured report uses GCC 15.2.0 and QEMU 10.2.1.

~~~sh
sha256sum --quiet -c SHA256SUMS
python3 -IB test_report.py
nice -n 19 taskset -c 2 bash build.sh "$SKR" "$NEW_TEMP" | cmp - result.json
~~~

The source is commit `8725ef5df3d32e8d699586880e7f425cba21dd72`, tree `4296242fe3615e7777b647e2127fdd730509a739`. The two policies share the CPU support objects. The driver compares the native executor object before and after the disabled range patch. It links each runner twice, first with the original workload and disabled observer, then with the enabled range counter and interval overlay. Existing failure injections and publication-context checks remain. The driver also rejects 24 in-memory corruptions.

The observations describe synthetic stress cases only. The original xmessage PC data does not retain ordered paths or emitted lengths. This test supplies neither a client result nor measurements of hardware cache operations, elapsed time, power or application speed.
