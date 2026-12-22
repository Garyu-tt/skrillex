# Physical diagnostic boot landmarks on one Switch Lite

The first verified P1GPU driver pass, end and prompt appeared in observations
**51 min 08 s to 53 min 28 s** after launch. The last paired counters there
span 2,177,021,324 to 2,193,047,228 retired instructions. The guest reached
the Xorg dispatch observation at periodic sample 576 in all three runs.
Those counters span only 51,389 instructions while the observation times
span 295.816 seconds. This is strong alignment at the sampling resolution.
It gives no instruction-exact threshold for a guest event.

Cells show **millions retired / time from launch to observation**. Wall
times are rounded to the nearest second. The machine-readable
[history](history.json) also retains exact calls and elapsed nanoseconds.

| Verified stage | G07 Native15 | G08 Native16 | G09 Native17 |
| --- | ---: | ---: | ---: |
| P1GPU then first prompt | 2,185.026 / 0:52:38 | 2,193.047 / 0:53:28 | 2,177.021 / 0:51:08 |
| Devices and read-only mount | 2,641.254 / 1:07:18 | 2,657.246 / 1:08:53 | 2,649.260 / 1:06:08 |
| Xorg help succeeded, prompt returned | 3,417.637 / 1:31:27 | 3,433.633 / 1:33:26 | 3,433.634 / 1:30:10 |
| Setup seal and prompt | 3,513.695 / 1:34:46 | 3,513.668 / 1:36:17 | 3,521.682 / 1:33:08 |
| Six manifest responses | 3,625.756 / 1:38:32 | 3,625.740 / 1:40:12 | 3,641.748 / 1:37:11 |
| Xorg launch acknowledged | 4,610.264 / 2:09:56 | 4,610.224 / 2:12:06 | 4,610.276 / 2:07:10 |
| Xorg READY response and prompt | — | 6,315.084 / 3:09:38 | 6,275.033 / 3:01:08 |
| Authenticated xdpyinfo | — | 7,659.762 / 3:55:07 | 7,603.710 / 3:44:11 |

G07 stopped at 5,831,241,971 retired before READY. The dispatch-to-READY
counter differences for G08 and G09 are 1,704,860,103 and 1,664,757,142
instructions over 3,453.714 and 3,233.049 runner seconds. READY-to-authentication
adds 1,344,677,710 and 1,328,677,702 instructions over 2,719.001 and 2,585.021
runner seconds. Both include work while awaiting input. G08 used six status
responses and G09 five. Clients were delivered about 40 and 47 seconds after
the respective READY observations. Client evidence concerns authentication.
It gives no proof of xmessage execution, a visible frame, guest 3D or KDE.

## Inputs and uncertainty

The Exoboot sources are in `docs/evidence/p1-g0N-nativeXX-physical-20261220`
for (N, XX) = (7, 15), (8, 16), (9, 17). Each public closure supplies launch
UTC and verified stage digests. The additional observations come from these
same directories.

| Run | Reports |
| --- | --- |
| G07 | G07-DRIVER-1154, G07-READINESS-1233, G07-DISPATCH-1311 |
| G08 | G08-DRIVER-1536, G08-READINESS-1616, G08-DISPATCH-1654, G08-READY-1752, G08-CLIENT-1837 |
| G09 | G09-DRIVER-2021, G09-READINESS-2100, G09-DISPATCH-2137, G09-READY-2231, G09-CLIENT-2314 |

For G07 the script adds the first six disjoint periods in Skrillex
`docs/evidence/p1-native15-g07-profile-20261220/cost.json` and cross-checks
all six snapshot digests. The observation times are transcribed from the
reports above. For G08 and G09 it verifies the exact metadata hashes of
eight anchors, checks their order and the hashes of all nested runner
prefixes against the saved authenticated endpoint. It reuses the four pure
counter declarations of the pinned public G09 timeline. The last complete
progress/runtime/cache triple in each prefix defines the counter cut.
No guest logs are opened. The semantic labels are taken from the verified
reports. Independent authentication of that evidence remains a separate job.

The observations are non-atomic. Launch timestamps have second precision.
Progress rows are spaced by 8,000,000 to 8,008,191 instructions. This spacing
bounds the ordinary sampling step only. Polling, command delivery and other
delays can exceed that step. Runner elapsed time starts on a different clock.
The G08 driver pass and end were already visible at 15:36:05 UTC without the
prompt. A driver line, a previous kernel message, frame count or elapsed-time
estimate alone cannot establish a prompt.

## A check on early progress estimates

Only G08 and G09 supplied dense paired histories here. At each eighth pair
from 8 through 264, use one run as the reference and the other as the target,
then reverse roles. All three methods predict **remaining runner seconds to
the paired counter at the prompt observation**. Each uses the current target
row and a different run's completed history.

| Model | Calculation | Mean absolute error | Worst absolute error |
| --- | --- | ---: | ---: |
| flat | Reference instructions still needed at the target's lifetime rate | 468.063 s | 2,029.844 s |
| matched | Reference seconds remaining at the same pair | 89.946 s | 136.365 s |
| scaled | Matched seconds times target elapsed divided by reference elapsed | 45.831 s | 101.571 s |

The flat model underestimated all 66 comparisons. At pair 32, about 256
million instructions, it was 18.5 to 20.2 minutes early. These are exploratory
comparisons on **two** trajectories with correlated observations. The errors
do not establish confidence limits. Native18 and the changed virtual output
path can shift both the workload and the timing.

## Reproduce

Run from this directory using Python 3.10 or later. Public aggregates suffice
for the comparison. Tests use synthetic inputs plus the public G09 parser.

```sh
sha256sum -c SHA256SUMS
python3 -B timing.py compare
EXOBOOT_ROOT="$EXO" python3 -B -m unittest -q test_timing
```

With the completed G08 and G09 observation directories and the public
source trees, the following verifies the byte-for-byte reconstruction.

```sh
python3 -B timing.py rebuild --exoboot "$EXO" --skrillex "$SKR" \
  --g08 "$G08_ARCHIVE" --g09 "$G09_ARCHIVE" | cmp - history.json
```

An optional G10 calculation accepts **one already saved, independently
verified nonterminal snapshot** with a closed observation window and 8–271
complete pairs. Supply the trusted metadata and owner digests separately.
The script checks those seals, the runner length and SHA-256, the wide-y
profile, the budget and complete counter sequence. It uses the preceding
multiple of eight, subtracts the additional observed runner seconds and
keeps signed estimates. It neither monitors a run nor verifies any prompt.
See the prospective G10 observations below for two physical examples.

```sh
python3 -B timing.py progress --exoboot "$EXO" --folder "$PROOF" \
  --snapshot-sha256 "$SNAPSHOT_SHA" --identity-sha256 "$IDENTITY_SHA"
```

## Prospective physical G10 observations

These estimates were computed during the [G10 diagnostic](https://github.com/Garyu-tt/exoboot/commit/7e5798a4456cd5c819503d9b520a98771784cb3b)
before receiving any first guest prompt. Both closed samples passed the separate
G10 early reader. The estimates never authorize guest input. They use the last
complete counter pair and refer to runner elapsed seconds. The observation
time can follow that pair by several seconds.

| UTC on 21 December 2026 | Last complete pair | Retired | Scaled remaining seconds using G08 | Using G09 |
| --- | ---: | ---: | ---: | ---: |
| [00:29:25.672777](estimate-1.json) | 68 | 544,258,270 | 2,582.267 | 2,522.249 |
| [00:44:16.725992](estimate-2.json) | 134 | 1,072,506,395 | 1,694.007 | 1,646.173 |

Snapshot SHA-256 values in row order

* `72791c706516c43a9efc38009f2217386c1fb1be88218dd3ddd231756176ba05`
* `f3e77ae9e956be4aad95fcf666c10fbda7f486e6755ab141ced62ceab46a6f44`

Observer identity SHA-256 is `8fd34c4f5784142503e7e8e7729d0c69f1457d9d97c2c4542137bf67e8d5c350`.
The [leave-one-run-out results](comparison.json) reflect two historical trajectories.
No formal confidence interval follows from the values in this table.
