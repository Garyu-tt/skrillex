# Where G11 spent the pre-Xorg budget on the Switch Lite

Between the last paired sample before the first primary and the six manifest
responses, G11 retired **4,106,077,716 more instructions** than G10.
Of that difference, **3,705,919,172 (90.25%)** had already accrued by
the respective readiness observations. Both runs were still on the same
1280 by 720 console resource through these checkpoints. Neither had
returned the Xorg supervisor response in those prefixes.

These observations localize the difference in the finite instruction
budget. The laptop lost its link twice in G11 while the Switch continued
to run. The two samples of the guest prompt were collected at different
delays. A prompt might have been present long before the observation.
The intervals include guest work, asynchronous device activity, waiting
for input and operator delays. They cannot isolate the cost of the
disconnects, the presenter or an individual guest function.

## Physical counts

All cuts use the last complete pair of runtime and cache samples available
in the named observation. Pair 261 precedes the second clear, the import of
resource 2, and the first primary scanout on both runs. By pair 262 both
runs had reached the second scanout. Producers 1 and 2 were clears, 3 and
5 were scanouts, and the other presentations were resource flushes.
Each complete frame row has an equal producer and consumer. No cursor
or readback appeared. Frame counts imply neither distinct pixel contents
nor distinct guest applications.

| Paired endpoints | G10 retired | G11 retired | G10 presentations | G11 presentations |
| --- | ---: | ---: | ---: | ---: |
| 261 to first retained prompt | 96,047,222 | 1,680,864,425 | 44 | 5,650 |
| Prompt to Xorg help and readiness | 1,256,583,021 | 3,377,684,990 | 741 | 8,272 |
| Readiness to six manifest lines | 200,098,258 | 600,256,802 | 229 | 1,539 |
| 261 to six manifest lines | 1,552,728,501 | 5,658,806,217 | 1,014 | 15,461 |

For an equal-length comparison, pairs 261 to 273 covered 96,047,222
instructions, 44 presentations and 185.602 seconds on G10. G11 covered
96,046,696 instructions, 47 presentations and 184.914 seconds. G11's
first retained prompt was at pair 471. Its full prefix included 5,668
frames, of which 5,651 preceded the last pair. Keep the two counts separate.

| From pair 261 to manifests | G10 | G11 |
| --- | ---: | ---: |
| Complete paired differences | 194 | 707 |
| Elapsed seconds | 2,989.052 | 10,685.873 |
| Runner calls | 193,116 | 760,849 |
| Fixed cache lookups | 666,329,975 | 2,687,887,327 |
| Misses | 306,797,666 | 1,101,653,837 |
| PC mismatch | 302,247,316 | 1,096,143,175 |
| Misses per lookup | 46.04% | 40.99% |
| PC mismatch per miss | 98.52% | 99.50% |
| Successful emissions | 306,787,939 | 1,101,596,973 |
| Overflow retries | 4,500,572 | 5,402,634 |
| HALTED samples at the checked kernel RIP | 5 | 58 |
| Sampled RIP in the selected pfn_valid interval | 10 | 165 |

Both use the same Native18 executable. Different activity mixes preclude
a cache speedup inference. The reported PC mismatch counts motivate
evaluating the index separately on matched workloads. The sampled
positions are not a cycle profile. The pinned Ubuntu symbol map contains
a local pfn_valid at 0xffffffff81453cb0 with the next symbol at
0xffffffff81453db0. Only this half-open interval counts, excluding other
instances of the same symbol name. HALTED requires status 12 and the
[previously checked RIP](../p1-g10-idle-20261221/). Progress records occur
about every eight million retired instructions. A short wait can be missed.

## Reproduce

The private inputs are the `runner.log` prefixes ending at the manifest
observations of [G10](https://github.com/Garyu-tt/exoboot/blob/40b1404da4ecded5a71a360ea965268b66c3ccd6/docs/evidence/p1-g10-native18-physical-20261221/G10-READINESS-0158.md)
and [G11](https://github.com/Garyu-tt/exoboot/blob/40b1404da4ecded5a71a360ea965268b66c3ccd6/docs/evidence/p1-g11-native18-physical-20261221/echo/README.md)
and the original Ubuntu System.map. The two earlier prefixes in each
file must also match their retained lengths and hashes. The reader
uses the pinned G10 sample checks. It reports only aggregates and input
digests. The public tests need only the repository. All five tests and
the two physical prefix replays passed in both Python modes on Linux.
The five public tests also passed in both modes on Windows.

```sh
sha256sum --quiet -c SHA256SUMS
python3 -IB test_console.py
python3 -IBO test_console.py
python3 -IB console.py --g10 "$G10" --g11 "$G11" --system-map "$MAP" | cmp - summary.json
python3 -IBO console.py --g10 "$G10" --g11 "$G11" --system-map "$MAP" | cmp - summary.json
```
