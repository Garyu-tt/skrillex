# Physical S31 cache audit and raw-progress addendum

The original independent report is preserved byte-for-byte in
[audit-packet.tgz](audit-packet.tgz): 141371 bytes, SHA-256
`703708675c41db0a25acd595a56b9a6f4cbb2295e901220cd4bbb05a735abb91`.
The archive contains the full readable report, 44 saved statistics/progress
pairs, 2538 native-sync records, all numerical CSVs, source snapshots and pins,
previous qualification receipts, and `analyze.py`. Its internal README hash is
`ec48d37067342330e648c87ad6f9fc537bb7a2d8c5d79565d6cd2b7efad402c7`.
[audit-packet.json](audit-packet.json) records the sealed inventory.

## Findings carried forward

The persistent fixed-cache session survives replay calls. Generic
`invalidated_blocks` does not count fixed-slot replacement. `native-blocks`
and `cache-hits` are execution observations at different validation stages,
not direct counters of lookup attempts or all compiler work.

In all 44 complete raw slices, `native-blocks − cache-hits` differs from the
nearest preceding full-sync log count by 57..9998, less than its 10000-call
reporting quantum. This independently supports the observed frequency of
emission/full-sync paths in this successful prefix. It does not identify their
cause or the time spent in the compiler.

| Interval | Host monotonic seconds | Retired/s | Reported reuse ΔH/ΔN |
| --- | ---: | ---: | ---: |
| 0 →176239246 retired | 214.470803 | 821740 | 71.00% |
| 160215694 →176239246 retired | 40.517379 | 395474 | 14.24% |
| 176239246 →328452180 retired | 365.874222 | 416025 | 20.19% |

The first two rows use only the immutable start snapshot. The final endpoint
was operator-reported when the original report was sealed. The following
addendum confirms it without altering that historical report.

## Addendum: later point now bound to saved raw text

[progress-probes.json](progress-probes.json) is an exact copy of root Exoboot's
saved progress packet, SHA-256
`17e8476e6184bd454f91a34f9b4ac908ce2c2288e8117dd7fa9ac3b9fe30edd0`.
Its representation is **UTF-8 text slices returned by the existing sole-owner
capture helper**, not a new binary capture. Original location:
`exoboot/docs/evidence/p1-stock-compressed-s31-20261218/progress-01/probes.json`.

Probe 1, capture offsets38496..42152, contains the 15:59:45 UTC marker, process
14550/starttime6181371 and this actual line:

```text
runtime-stats final=0 mode=native elapsed-ns=580345024466 clock-valid=1 retired=328452180 calls=40106 rip=ffffffff81233eea results=40106 native-blocks=154920630 cache-hits=72877144 counter-overflow=0 status=6 accounting-fault=0
```

Every field originally supplied by the operator matches it. The raw record
also supplies the previously unknown status, clock validity, overflow, RIP,
results and final fields. [raw-late-point-confirmation.json](raw-late-point-confirmation.json)
records the exact comparison and source identity. The remaining probes are
preserved for continuity; no new speed estimate or acceptance threshold is
inferred from them here.

The observed lack of cause attribution led to the separate
[opt-in diagnostic change](../../P1-FIXED-CACHE-DIAGNOSTICS-20261218.md).
S31 continued running with its original runtime. This audit and addendum do
not claim completion, KDE, a displayed guest frame or hardware acceleration.
