# Physical G04 translation and cache counters

The [closed Switch Lite run](https://github.com/Garyu-tt/exoboot/commit/c3021099957e910399a2c26410cebb763e16ccf5)
used Native12, dense two-way storage and v2 accounting. The 673 complete
record pairs cover 5,379,814,652 retired instructions in 9,414.149075
seconds of the native runtime clock. All 667,486 calls returned an
accounted result. The terminal unsupported instruction and the Xorg
history are documented in Exoboot. The runner time includes waiting
between diagnostic inputs.

| Observed counter | G04 |
| --- | ---: |
| Guest instructions per second | 571,461 |
| Cache lookups | 2,370,752,753 |
| Prefix hits | 1,002,373,837 |
| Full hits | 445,287,292 |
| Misses | 923,091,624 |
| Misses recorded as PC mismatches | 913,500,682 (98.961% of misses) |
| Empty, budget, span, system, bytes | 9,444,163 / 145,502 / 5 / 0 / 1,272 |
| Successful emissions and final sync total | 923,070,272 |
| Additional emitter calls on overflow | 9,442,617 |
| Total emitter calls per second | 99,054 |
| Lift failures / emit failures | 11 / 0 |

Both hit counters count lookups. Their sum exceeds the completed-block
hit counter by 3,412. The denominator for the 61.06335% lookup hit rate
is total lookups. Only the terminal sync total is exact. The 92,307
intermediate markers are 10,000 syncs apart. The CSVs report bounds
between markers.

## Where the workload changes

At the first sample at or above one billion retired instructions, the
cumulative rate was 767,234 IPS with 108.861 successful emissions per
thousand instructions. The remaining interval ran at 539,983 IPS and
185.909 emissions per thousand. The last 377,320,815 instructions reached
209.343 emissions per thousand. The CPU cost of each emission, validation
and sync is unknown. A PC mismatch can also occur on a first visit or
after capacity pressure. These counters alone cannot predict a gain
from a new index or additional ways.

[The comparison](compare.json) also contains G03. All 18 shared nominal
windows have different actual endpoints. Seventeen have different end
PCs. The two runs ended in different libraries and had different diagnostic
sequences. The difference in average throughput cannot be attributed to
a code change. Keep the two-way profile for the next compatibility check.

## Reproduction

```sh
python3 -IB check.py
python3 -IB check.py --logs "$G03_RUNNER" "$G04_RUNNER"
```

The first command checks the published counters. The second reproduces
all three reports byte for byte with the [existing parser](../p1-native11-g03-profile-20261220/runner_slices.py).
It uses the original sealed logs and the G04 sibling proof directories.
Of the 53 ordered snapshots, two added no complete statistics pair.
[The 51 intervals](proofs.csv) use the latest complete record available
at each advancing observation. The timestamps label snapshots and can
lag the corresponding program event. [Instruction windows](bins.csv)
use the first record at or beyond each nominal boundary. Both partitions
sum to the same instruction, call, lookup, miss and emission totals.
