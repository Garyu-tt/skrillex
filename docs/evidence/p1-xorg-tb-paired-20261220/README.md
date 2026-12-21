# Exact changes in two-way hits on fresh Xorg help traces

Page XOR changed **3,204 outcomes** in the first trace while increasing
total misses by only ten. Mixed changed 2,464 in the second trace while
increasing misses by two. Each candidate both gained and lost hits in
every trace. All three candidates changed the sign of their net effect
across runs. These are QEMU translation-block (TB) counts.

Each saved miss is a stock miss and a candidate hit at the same TB start.
Each lost hit is a stock hit and a candidate miss. Net savings equal saved
minus lost. Positive values mean fewer misses.

| Fresh trace | Stock misses | Index | Saved | Lost | Net savings | Candidate misses |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| 1 | 5,969 | Page XOR | 1,597 | 1,607 | −10 | 5,979 |
| 1 | 5,969 | Mixed | 1,702 | 1,318 | +384 | 5,585 |
| 1 | 5,969 | Fold10 | 1,722 | 1,396 | +326 | 5,643 |
| 2 | 5,470 | Page XOR | 1,087 | 803 | +284 | 5,186 |
| 2 | 5,470 | Mixed | 1,231 | 1,233 | −2 | 5,472 |
| 2 | 5,470 | Fold10 | 1,164 | 1,467 | −303 | 5,773 |
| 3 | 5,793 | Page XOR | 1,474 | 916 | +558 | 5,235 |
| 3 | 5,793 | Mixed | 1,435 | 1,443 | −8 | 5,801 |
| 3 | 5,793 | Fold10 | 1,404 | 1,754 | −350 | 6,143 |

Each run had 713,078 TB starts, 4,113 distinct PCs and 4,154 fully
associative (FA) LRU misses. The three PC digests and three digests of
first-seen tag order all differ from each other and their counterparts
in the [earlier study](../p1-native12-xorg-tb-20261220/README.md).
ASLR stayed enabled. These fresh runs cannot recover the earlier runs'
exact pairs. Layout alone cannot account for changes in tag order.

## Recording and checks

The driver imports the unmodified recorder and index functions from
be3c5a5. It checks the SHA-256 seals of both imported modules. The recorder
checks the 2,535,552-byte guest Xorg ELF, its loader, 56 library files,
qemu-x86_64 and bubblewrap before and after the experiment. Its isolated
dependency check found 33 shared objects in addition to the loader and
vDSO. A plain invocation and three logged invocations of Xorg -help
returned 0 with empty stdout and 6,666 stderr bytes each. The stderr
SHA-256 was 0efe03b4ce1d1a9c30cee92d07b8c86426b88d3fcb52abeb7ad75423f8a8997b.

The original bubblewrap path is mandatory. It isolates networking,
mounts verified inputs read-only and uses a private scratch tmpfs.
Each child has 12 seconds of wall time, 8 CPU seconds, a 1 GiB address
space limit and a 64 MiB file limit. One CPU and nice 19 apply to the
entire experiment. The recorder parses exec,nochain logs from anonymous
memory files. No raw traces or per-reference flags are published.

One pass over each parsed tag sequence updates all four 768-set,
two-way models and the FA reference. All start cold with 1,536 entries.
Each set probes both ways, fills a vacant way first and sets the victim
bit to the other way on a hit or insertion. This assumes every execution
succeeds and each miss publishes a cacheable block. All four models use
the same stream within a trial.

For each alternative the eight joint counts use the index
4 × FA miss + 2 × stock miss + candidate miss, with each miss equal
to zero or one. Cells 2 and 6 contain saved misses. Cells 1 and 5
contain lost hits. All first references go into cell 7. The driver
derives each model's FA disagreements from these cells and applies
the [bounds method](../p1-cache-directional-hits-20261220/README.md)
to the **same fresh trial**. All nine comparisons passed the overall
and FA-stratified bounds checks. For example, the first trace permits
0–1,831 saved misses and 10–1,841 lost hits for Page XOR under the
marginal counts alone. Its exact counts lie within those intervals.

The original recorder's OrderedDict implementation independently checks
the victim model on controlled streams in the tests. Tests also cover
slot vacancy, FA capacity, one-shot input, malformed counts, blocked
execution and all retained cells. They never invoke QEMU.

## Scope and reproduction

QEMU and Skrillex may split code at different boundaries. PC-only
simulation omits byte validity, permissions, system operations, budgets,
invalidations, overflow, publication costs, indexing cost and instruction
cache synchronization. Xorg help includes loader and library activity.
It provides no measurement of a running graphical session or Switch
performance. The sign changes do not support changing the default index.

Use a Linux checkout with LF line endings and Python 3.9 or later.
Both scripts find the sibling studies under docs/evidence. For a separate
working directory, set SKR_EVIDENCE to that directory. Run the tests
from the directory containing this report.

~~~sh
python3 -B -m unittest -v test_live_pairs
~~~

For a fresh experiment, set XORG to the exact original guest ELF and
LIBS to the sealed extracted library directory. The private inputs are
excluded. ASLR can change the digests and counts on another run.

~~~sh
python3 -IB live_pairs.py "$XORG" "$LIBS" > fresh.json
~~~

The retained result.json SHA-256 is
a3a0c629e396dd8045b73350fa0bd2fe8982e78ef36cc7d7b7bd8d2c2321c388.
