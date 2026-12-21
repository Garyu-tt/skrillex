# G10 returned to the kernel idle path after the last display update

On the Switch Lite, 121 of the 167 progress samples following the second
[display disable](https://github.com/Garyu-tt/exoboot/blob/97e4c32eaf1313de70c37420551a443f20af073e/docs/evidence/p1-g10-native18-physical-20261221/G10-RESOURCE-0427.md)
through the 05:11:09 UTC checkpoint on 21 December 2026 recorded a halted
CPU. All 121 point to `pv_native_safe_halt+0xb`. There were 46 other
samples and 1,328,455,090 more instructions between the first and last
samples in that interval. The longest sequence of halted samples was nine.

The original 6.8.0-151-generic kernel was booted with `nokaslr`.
The [launcher](https://github.com/Garyu-tt/exoboot/blob/97e4c32eaf1313de70c37420551a443f20af073e/docs/evidence/p1-g10-native18-physical-20261221/launch_stock_gpu_g10.sh)
seals its compressed input. The [symbol map](../p1-kernel-inflate-symbols-20261218/)
places the sampled address inside the 16-byte interval beginning at
`ffffffff8226e530`. The pinned kernel ELF has STI and HLT immediately
before the recorded RIP `ffffffff8226e53b`. This is a static byte check.
The halt status independently comes from the running translator.

In Native18 [HALTED is status 12 and RIP already follows HLT](https://github.com/Garyu-tt/skrillex/blob/8725ef5df3d32e8d699586880e7f425cba21dd72/include/skrillex/x64_run.h#L24-L39).
The [host clock branch](https://github.com/Garyu-tt/skrillex/blob/8725ef5df3d32e8d699586880e7f425cba21dd72/tools/linux/replay_system.c#L210-L222)
can wait for an interrupt and continue. Status 6 at these samples is a
slice budget boundary. Neither value establishes a terminal exit.
The repeated address alone cannot diagnose the state of Xorg, the reason
for display disable or the contents of the window.

## Physical counters

The comparison uses equal counts of complete progress records immediately
before and after frame 1,659. Each column spans 166 differences between
167 samples. The step across the frame is excluded. The before window
includes client startup. The workloads differ.

| Quantity | Before | After |
| --- | ---: | ---: |
| Samples reporting HALTED | 2 | 121 |
| Retired instructions | 1,328,670,734 | 1,328,455,090 |
| Replay calls | 166,796 | 285,105 |
| Instructions per elapsed second | 488,187 | 473,404 |
| Fixed cache lookups | 604,266,300 | 617,397,016 |
| Misses | 300,073,618 | 316,788,626 |
| PC mismatch share of misses | 99.280% | 99.825% |
| Emitter calls | 302,185,781 | 317,331,752 |
| Successful emissions | 300,062,841 | 316,788,626 |
| Overflow retries | 2,122,940 | 543,126 |
| Sampled synchronization sizes | 30,006 | 31,679 |
| Mean of sampled sizes, bytes | 443.685 | 400.501 |

[Raw aggregates](result.json) include 1,169 complete samples. Sampling
is instruction-driven. The fraction of observations reporting HALTED
does not measure wall time spent idle. The [arena](https://github.com/Garyu-tt/skrillex/blob/8725ef5df3d32e8d699586880e7f425cba21dd72/tests/x64_native_fixed_cache_arena.c#L24-L31)
prints one size per 10,000 synchronizations. A periodic workload can bias
that sample. It cannot establish total bytes, time spent synchronizing
or the benefit of a replacement policy.

## Reproduction

The four inputs are the private 05:11:09 snapshot directory, a read-only
copy of the installed System.map, the original vmlinuz and the exact public
G10 launcher. The snapshot reader only opens snapshot.json and runner.log.
The program verifies the fixed digests before processing. A later prefix
will fail the input check. The output contains aggregate data only.
It requires Python 3.10 or later and the zstd executable.

```sh
sha256sum -c SHA256SUMS
python3 -B test_measure.py
python3 -IB measure.py --snapshot "$SNAPSHOT" --system-map "$SYSTEM_MAP" \
  --vmlinuz "$VMLINUX_ZSTD" --launcher "$G10_LAUNCHER" | cmp - result.json
```

The same four local tests and aggregate comparison ran with Python
optimization enabled. No changes were made to the running guest,
the cache policy or the presenter.
