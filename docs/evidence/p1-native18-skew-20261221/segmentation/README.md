# Conditional segmentation of synthetic x86-64 TB paths

**The published xmessage counts cannot reconstruct actual Skrillex block starts.** In `p1-native18-xmessage-20261221/measure.py`, work() increments a Counter for each execution PC. process() separately collects translated bytes and checks that the two PC sets agree. The dynamic order has already been lost. The public JSON retains aggregates. The previous probe system.c tests each instruction with a limit of one. Its successful coverage result answers a different question from segmentation.

## Replay

From this directory, set SKR to the public Skrillex checkout and select a permitted CPU. Use Linux AMD64, GCC and Python 3. No QEMU run, xmessage launch, device or external log is required. All TB-shaped examples are synthetic. The test only executes decoder code.

~~~sh
sha256sum -c SHA256SUMS
nice -n 19 taskset -c 2 python3 -B run.py "$SKR" | cmp results.txt -
~~~

The source manifest pins both CPU code and prior probe files. Only the two decoder/USIR translation units, adapter.c and the prior system.c are compiled. The macros match the earlier Native18 coverage test. Both Python modes (normal and -O) produced SHA-256 `66c811b17f09480d5bfe92bb812342fe5ed4ab89e687448d017d27f27e1962f0` for results.txt.

## What was measured

The adapter calls the actual in-tree system dispatcher and internal system-profile lift entry point from `source/x64_lift_internal.h`. The flat public API has different RET semantics. No generated instructions run. The Python side builds one immutable address map, checks ordered entry edges and compares predicted instruction totals with the published one-step probe. It permits up to 128 entries and 4,096 positions. Output is hexadecimal PC / end classification / instruction positions. A system row denotes a dispatcher step outside lifted USIR. A prefix row is a valid lift stopping before another operation, such as a dispatcher opcode.

* The synthetic branch loop contains the six-byte word IMUL encoding `66 41 0f af 14 04`. The preceding NOP ends before memory. The two-byte memory operand is isolated. The ADD and Jcc travel together. Three input entries give seven lifted starts.
* Input entries 0x4ffe and 0x5000 merge into one four-instruction candidate across a readable page boundary. An assumed two-instruction call budget produces two starts. An initial interrupt shadow instead splits after the first instruction. A full six-byte IMUL crossing a page is recognized. Its first three bytes alone are rejected.
* In the synthetic AABA and ABAA paths, both histograms are A×3 and B×1, and each sequence has nine instruction positions. A four-instruction call quantum yields **five versus six** starts. The difference comes from the same call boundary landing inside different blocks.
* Independent controls cover the 64-instruction cap, LFENCE, near RET, REP entry and eight rejection cases. The controls reject inconsistent bytes, impossible or missing edges, ambiguous tails and unsupported continuations.

## Assumptions and limits

Every supplied TB must execute completely, once per listed entry, in one stable address space and in the listed order. Every memory access must succeed, with immutable instruction bytes and executable mappings. The first call starts with the supplied quantum. Each position consumes one unit, with no hidden instructions, guest interrupt, exception, context switch, budget yield or self-modification. The initial shadow is an input. Subsequent calls and their budgets are hypothetical. The adapter only follows modeled control edges and ends the projection at unmodeled system transfers. REP entry alone establishes no iteration or retirement count.

`source/x64_run.c` polls interrupts before selecting PC and limit, bounds a full view to 960 bytes and permits executable fetch across mappings. A system instruction can bypass the lifter. A memory instruction can fault before completion. A short fetch can become an instruction fault, and page-table A-bit alias changes can force a refetch. REP can restart without retirement. A TB entry log gives none of these completion guarantees. Missing byte coverage is treated as unknown. Even when a branch fixes the end uniquely, unknown unconsumed bytes can affect cache comparison.

A future conditional projection would need ordered entries, a code version per entry, matching bytes, trustworthy completion information and explicit budget and system-state assumptions. Exact cache misses, translations or synchronization costs require observing the actual runner with its permissions, byte comparisons, invalidations and scheduling. These tests establish no physical execution count or performance change.
