# Physical G04 and G06 through guest readiness

Both runs returned a fresh prompt after the readiness sequence. The recorded Xorg help exit code was zero in each case. The completion records explicitly disclaimed starting a server, claiming a frame or making the original root writable. These prefixes provide no evidence of a working desktop.

Within a common interval of about 752 million retired instructions during readiness, G06 retired 1.42% more instructions per second and made 2.22% fewer emitter calls per 1,000 instructions. The time intervals for the complete readiness sequence overlap. With one run per build, these data do not establish an effect of changing guest RAM.

## Scope of the two immutable prefixes

The run labels come from the physical qualification records. Each prefix ends with the first saved proof used here that contains the complete readiness marker and the next prompt. The comparison discards later observations.

| Run | Build and guest profile | Proof start on 2026-12-20 UTC | Complete periodic rows | Last row, retired | Last row, elapsed s |
| --- | --- | --- | ---: | ---: | ---: |
| G04 | Native12, profile16, 1,536 MiB | 02:42:44.064449 | 435 | 3,481,685,867 | 5,642.160 |
| G06 | Native14, installed1280, 1,280 MiB | 06:21:26.648549 | 426 | 3,409,585,441 | 5,433.961 |

Each row combines adjacent, newline-terminated progress, runtime and fixed-cache v2 records. Every row here has final=0. The final_row object in the JSON holds the last periodic row in that prefix. It can precede the prompt even when the proof contains the prompt. The difference between the two last elapsed times includes different instruction counts and operator timing.

## Arrival times and the operator interval

Times below are intervals in seconds on the observer clock. Each endpoint lies between the start of the last recorded size check that lacked the complete marker and the start of the first matching range retrieval that included it. For each duration we subtract the latest possible start from the earliest possible end, and the earliest possible start from the latest possible end. Lower bounds are clipped at zero. Values are rounded to the nearest millisecond. These are sampling bounds under append-only, ordered logging. The delay between guest execution and visible output is unknown.

| Interval | G04 | G06 |
| --- | ---: | ---: |
| First prompt to first additional byte | 0–50.361 | 6.743–120.039 |
| First prompt to readiness start | 586.625–651.924 | 540.000–660.057 |
| Readiness start to Xorg help status | 1,685.337–1,764.226 | 1,561.703–1,682.892 |
| Readiness start to completion marker | 1,740.334–1,827.930 | 1,650.264–1,742.572 |
| Readiness start to fresh prompt | 1,740.334–1,827.930 | 1,682.528–1,789.729 |

The time from the first prompt to readiness includes waiting for operator input, command delivery and guest processing. The first additional byte is only a proxy for visible activity. The records do not separate human delay from these other costs. The rows below that precede readiness can include active polling while the guest waits. The comparison of readiness itself starts after the readiness marker, excluding this interval. The Xorg help status measures arrival within the sequence. It does not isolate Xorg execution time.

## Counter comparisons

The two runs reached the readiness start marker at different amounts of retired work. Each comparison window below uses the same ordinal pair of periodic rows inside the relevant stage in both runs. The stages are wider than those windows. The raw instruction counts for each pair differ slightly because reports follow completed execution batches. Each cell gives G04 followed by G06.

| Interior window | Row boundaries | Retired instructions/s | Misses per 100 lookups | Emitter calls per 1,000 retired |
| --- | ---: | ---: | ---: | ---: |
| Start to initrd release | 0–118 | 796,424 / 792,202 | 20.78 / 21.12 | 101.10 / 102.68 |
| Initrd release to init | 129–243 | 668,407 / 694,579 | 31.99 / 29.92 | 129.06 / 119.37 |
| Init to GPU probe end | 262–268 | 560,088 / 502,849 | 36.59 / 42.10 | 154.92 / 217.91 |
| GPU probe end to readiness start, including operator interval | 285–308 | 536,890 / 573,015 | 44.76 / 41.25 | 181.46 / 156.55 |
| Readiness start to completion | 325–419 | 532,374 / 539,918 | 45.28 / 44.32 | 185.84 / 181.71 |

The start of readiness falls between periodic rows 317 and 325 for G04 and between rows 308 and 316 for G06. In runner time those ranges are 3,820.692–3,955.720 s and 3,644.949–3,777.291 s. At that marker G06 had retired 8.0–136.1 million fewer instructions. Equal milestone names alone do not ensure equal amounts of work.

At the earlier shared checkpoint, row 330, the two runs had retired 2,641,242,839 and 2,641,216,511 instructions in 4,041.109 and 4,010.761 s. At the final shared ordinal, row 426, they had retired 3,409,650,684 and 3,409,585,441 instructions in 5,490.368 and 5,433.961 s. These checkpoints compare cumulative work across potentially different stages. Row 426 may straddle readiness completion in G06.

### Readiness, row 325 to row 419

| Measured field or bound | G04 | G06 |
| --- | ---: | ---: |
| Retired instructions | 752,392,247 | 752,348,268 |
| Runner time, s | 1,413.277 | 1,393.449 |
| Fixed-cache lookups | 301,887,995 | 301,421,762 |
| Prefix hits | 112,294,642 | 113,585,600 |
| Full hits | 52,904,955 | 54,260,035 |
| Misses | 136,688,398 | 133,576,127 |
| PC mismatch misses | 133,534,279 | 130,415,342 |
| Emitter calls | 139,820,780 | 136,708,228 |
| Overflow retries | 3,136,257 | 3,136,504 |
| Sync count bounds | 136,680,001–136,699,999 | 133,560,001–133,579,999 |

The counters show considerable cache pressure in both runs. PC mismatches account for 97.69% and 97.63% of the observed misses in this window. This category alone cannot separate first visits, capacity pressure and conflicts between addresses that map to the same set. A changed guest memory map, code paths, build changes, scheduling and asynchronous input can all change the instruction stream. Repeated trials with the same build and controlled inputs would be required to estimate the effect of a specific change.

### How to read the data

- The parser checks common identity within each run, snapshot and input digests, byte ranges against the pinned full prefixes, marker order, matching readiness identifiers, status, scope and a second matching prompt. It uses the first complete occurrence when later diagnostics repeat kernel messages.
- The observer sampled the two logs separately. The lower counter bound is the last complete row from a runner poll preceding an absent marker. The upper bound is the first row beginning beyond the next runner poll after a present marker. For a common interior the later upper bound starts the interval and the earlier lower bound ends it. The last minute polls that still lacked the completion marker give rows 433 and 419. No later counter bound is assumed for completion or the fresh prompt.
- In result.json, event_bounds uses accumulated runner fields. Observer durations use the observer clock only. The readiness_begin_to_last_row field stops at the last periodic row, independently of prompt timing. No absolute host clock alignment or interpolation is assumed.
- For each interval, delta holds end minus start. Rates divide by the measured elapsed-ns, lookups or retired as appropriate. The per_ki fields use decimal thousands. Runtime native-blocks and cache-hits are preserved separately from fixed-cache hit_prefix, hit_full and misses. All six miss categories sum to misses. Emitter calls include overflow retries.
- Each recorded syncs tick increments by 10,000. The script checks this cadence and takes the last tick preceding each row. Assuming ordered logging, up to 9,999 events remain unreported at each boundary, so an interval count differs from the tick difference by at most 9,999. Row zero starts at exactly zero. A last_size sample cannot determine total bytes. These counts give no direct time spent in synchronization, validation, translation or GPU work.
- The data contain one realization per configuration. The intervals reflect sampling uncertainty only. They are not confidence intervals for repeated runs.

## Reproduction

Python 3.10 or later and its standard library suffice. Run the tests from this directory. They use synthetic inputs and the included aggregate result. They require no private files.

~~~sh
python3 -B -m unittest -v test_compare
~~~

For an independent replay, supply both local archive roots explicitly. Each root contains the observations directory and the proof directories for that run. Use the original immutable archives with unmodified headers and timestamps. The combined digest in each run is SHA-256 over the concatenated binary SHA-256 digests of the selected files in read order. The script pins those digests, checks the final snapshot independently and rejects data outside the fixed selection. It reads no later log content. No device or network access is required.

~~~sh
python3 -B compare.py --g04 "$G04_ARCHIVE" --g06 "$G06_ARCHIVE" > replay.json
cmp replay.json result.json
~~~

The package includes only the aggregate comparison, source, tests and this document. The original logs, paths, prompt, challenge values, addresses and machine identifiers stay in the local archives.
