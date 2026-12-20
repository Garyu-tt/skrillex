# Fixed-cache lookahead across an x86 page boundary

The optional memory lookahead reduced requested executable bytes on the
warm path by **32.72%**. When the test cleared the code page's accessed
bit before each call, requested bytes increased by **0.44%** and the
number of spans increased from seven to nine. The timing control showed
large variation between identical binaries. These results leave the
default profile unchanged.

This is a synthetic AArch64 core experiment under QEMU Cortex-A57.
The source is [Skrillex 1976810](https://github.com/Garyu-tt/skrillex/commit/19768100914f53e569cf37faef57a68dd1af2186).
Both variants use the same 1,536-slot dense two-way cache. Only the
candidate defines SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1. The test
contains the MOVLHPS register instruction observed in G07. The surrounding
memory operations, page tables and instruction stream are synthetic.
It does not measure Switch, Xorg, Ubuntu or GPU performance.

## Path and accounting

The [fixture](pilot/mixed.c) ends INC EAX at a page boundary. The next
page starts with MOV ECX,[RBX], MOVLHPS XMM0,XMM2 and MOVHLPS XMM0,XMM2.
The two-byte prefix plus 15 bytes of lookahead can replace a full
960-byte probe. An accessed-bit update can affect a code alias, so the
implementation restores the full window before comparing it again.
The following counts are per warm call. Both variants retire four
instructions in two native blocks with two executed hits.

| Initial page state | Lookahead | Full fetches | Requested bytes | Spans | A-bit commits |
| --- | --- | ---: | ---: | ---: | ---: |
| Set | Off | 3 | 2,882 | 5 | 0 |
| Set | On | 2 | 1,939 | 5 | 0 |
| Cleared | Off | 3 | 3,842 | 7 | 1 |
| Cleared | On | 2 | 3,859 | 9 | 1 |

A full-fetch count misses the extra window restoration. The separate
requested-byte and span counts include it. The [driver](pilot/compare.py)
checks the four exact budgets, A-bit and page-table alias cases, remaps,
page permissions, prefix changes and SoftFloat controls. The fixture
compares architectural state with the USIR path, including XMM bytes,
flags, retired instructions and memory. Each timed bracket repeats the
warm call 8,192 times and checks its counters. The timer includes the
in-loop checks, guest state setup and fixed-cache execution.

## Timing controls

In the [first eight pairs](pilot/result.json) the median time change
with lookahead was −15.294% for A set and −14.352% for A cleared.
Execution order mattered. With A set the off-first median was −32.341%
and the on-first median was −1.100%. This motivated a second experiment.

The [balanced driver](balanced.py) runs four shuffled blocks, each
containing all eight combinations of candidate, label order and initial
A-bit scenario order. Label 0 always runs the baseline. Label 1 runs
either that **same executable** or the lookahead build. Each new QEMU
process runs one warmup pair and four measured pairs with alternating
scenario order. Both processes within a trial start with the same
scenario. Each scenario contributes one median per process. Changes
are computed as 100 × (label 1 / label 0 − 1) within each trial.
Raw per-batch rows group the set and cleared measurements in that order.
The clear_first field and batch parity give actual execution order.

| Label 1 | Scenario | Faster pairs | Median change | Range |
| --- | --- | ---: | ---: | ---: |
| Identical baseline | A set | 10/16 | −7.730% | −24.398% to +71.147% |
| Identical baseline | A cleared | 7/16 | +2.264% | −23.204% to +51.900% |
| Lookahead | A set | 10/16 | −10.436% | −48.158% to +41.920% |
| Lookahead | A cleared | 9/16 | −3.984% | −48.323% to +56.996% |

The [summary](summary.json) retains both order splits. For A cleared,
the lookahead change goes from −8.728% when baseline ran first to
+9.404% when lookahead ran first. Repeated batches in a process are
dependent. The spread and the identical-binary comparison prevent a
reliable speedup claim. The workload frequency of these paths in a
physical boot remains unknown.

## Reproduce

From this directory on Linux, first replay the saved [measurements](measurements.json)
with Python 3.11 or later. These commands do not execute guest code.

~~~sh
(cd pilot && python3 -B -m unittest -q test_compare test_review)
python3 -B -m unittest -q test_balanced
python3 -B balanced.py measurements.json | cmp - summary.json
~~~

A new run needs the corresponding local Git objects, GNU Make, AArch64
GCC and G++, static libraries and qemu-aarch64. The driver uses one
logical CPU at nice 19 and a fresh temporary build. Choose a new record
path outside the source tree. No physical input or VM disk is required.

~~~sh
python3 -B balanced.py "$NEW_RECORD" --run ../../..
~~~

The measured run used GCC 15.2.0 and qemu-aarch64 10.2.1. The JSON
records all 640 brackets, including warmups, mode and label, relative
monotonic times, per-thread CPU nanoseconds and individual counters.
Its SHA-256 is `2e1f14cff5770962529cf1bb84d61c22595fa9413cadef50ae197ca4f4ba1cb7`.
