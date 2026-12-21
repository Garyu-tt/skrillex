# Native11 on physical G03 through the LLVM stop

The original runner is eb8e343d44fd297e2dee77eefabb5450288d1913.
[Terminal records and inventory](https://github.com/Garyu-tt/exoboot/blob/1d608dff25a5b0d0f357a92535111b8d9dc3a097/docs/evidence/p1-g03-native11-physical-20261219/G03-CLOSED-0035.md)
identify the private source log by SHA-256. These tables contain only
derived counters. The unmodified Ubuntu guest retired 6075648321
instructions in 10781.55 runner seconds, averaging 563522 per second
including event handling and waits.

| Region | Instructions/s | Cache misses per lookup |
| --- | ---: | ---: |
| Through first complete sample at or above 1 billion | 768935 | 22.52% |
| Remaining run through the unsupported CALL | 535303 | 44.10% |
| Entire run | 563522 | 40.21% |

The regions did different work. Of all 1086652389 misses, 99.10%
were recorded as PC mismatches. These counters do not distinguish
cold, conflict and capacity misses. Completed block hits and lookup
hits differ by 3749. The final synchronization count 1086622803
equals the number of successful emissions. Intermediate synchronization
counts have bounds from the periodic records every 10000 events.

The parser checks 1518 paired runtime and fixed-cache records, 108662
synchronization markers, monotonic totals and the stop. Each of the 44
private observations was linked to the final log by recomputing its
prefix SHA-256. The CSV bins use the first complete sample at or beyond
each threshold with no interpolation. The last bin is partial.

With G03 set to the closed runner.log and its sibling proof directories
preserved, the following commands reproduce the included files.

```sh
python3 -B check_slices.py "$G03"
python3 -B runner_slices.py "$G03" | cmp - g03-summary.json
python3 -B runner_slices.py "$G03" --view bins | cmp - g03-bins.csv
python3 -B runner_slices.py "$G03" --view proofs | cmp - g03-proofs.csv
```

A second completed run can be supplied with `--g04 "$G04"`. Compare
both the actual boundaries and final PC for nominally shared windows.
Even a match needs confirmation of guest milestones, inputs and host
conditions. No G04 measurement is included. To isolate associativity,
the next controlled comparison needs a shared dynamic instruction
stream, 1536 slots in both configurations and identical checks on code
bytes, permissions and synchronization. The aggregate counts alone do
not predict the result.
