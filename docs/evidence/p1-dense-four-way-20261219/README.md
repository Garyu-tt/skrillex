# Opt-in dense four-way comparison

The [earlier static Xorg survey](../p1-g02-cache-probe-20261219/STATIC-ELF.md)
suggested testing more ways with the existing index. The comparison
keeps 1,536 executable slots of 4,096 bytes, the uncached 64 KiB overflow
path and the leased 8 MiB mapping. The opt-in profile has 384 sets,
compared with 768 in the dense two-way profile. It uses a single byte
per set, packing four ordered two-bit way numbers from least to most
recently used. Reset zero is distinct from every valid permutation.
The layout occupies 8,040,832 bytes, down from 8,041,216 bytes.

Only the hosted fixed-cache component profile accepts
`-DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_FIXED_CACHE_4WAY=1`.
The four-way flag replaces `-DSKR_X64_FIXED_CACHE_2WAY=1`.
Combining them, requesting a wide four-way layout or setting the new
flag to zero fails compilation. No build default, Exoboot preset,
running guest or runtime image was changed.

Prefix scanning and full matching use the same set count and width.
Matches take priority over holes. Replacement still touches only on
successful publication or reuse. The owner lease, executable walks,
byte comparison, budget checks, A-bit refetch, overflow refusal, cache
maintenance and PE checks are unchanged.

## Generated-code counts

The component gate cross-compiles with GCC 15.2 and executes generated
AArch64 on QEMU 10.2.1 using the Cortex-A57 model. Each case runs 64
passes over synthetic branch-connected AMD64 blocks and checks reference
registers, flags, RIP, retirement, guest RAM and page tables. The linker
wrapper counts actual emitter calls. Sync counts matched those calls in
these four cases.

| Working set | Blocks | Two-way hits | Four-way hits | Two-way emissions | Four-way emissions |
|---|---:|---:|---:|---:|---:|
| Three in one original set | 192 | 0 | 189 | 192 | 3 |
| Four in one original set | 256 | 0 | 252 | 256 | 4 |
| Five in one original set | 320 | 0 | 0 | 320 | 320 |
| Two plus three in different sets that merge | 320 | 126 | 0 | 194 | 320 |

Both geometries retained 3,072 cross-call hits after 1,536 cold fills.
The 5,448-byte block stayed uncached. Its eight executions required
16 emitter calls and eight synchronizations. The controls also cover
exact-fit and overflow boundaries, failure recovery, SMC, PTE aliases,
NX faults, reduced budgets, concurrent lease refusals, session reset
and simulated PE mismatch.

## AMD64 metadata controls

The selector and replacement function are checked against the prior
Python LRU model for eight passes per address sequence. The optional
inputs are the closed G02 log and the original Ubuntu Xorg ELF.

| Input | SHA-256 |
|---|---|
| G02 runner.log | `b59c99c560095f31d66d7c2709643fa7c4d700576448b4ac476d93e2b956cf3d` |
| Xorg | `f90b527b655f1cd38311e42360e3131d6b034ddac14129427063a9f1c1c6a705` |

The log contributes 709 sparse progress RIPs. The ELF contributes the
first 1,024 sorted static .text candidates at zero load bias, identified
by GNU objdump 2.46 using the earlier survey method. Repeating either
sequence is synthetic. These addresses are used only as metadata tags.
Over the seven warm passes, the two-way and four-way selectors recorded
602 and 77 misses on the repeated RIPs, and 2,814 and 1,687 misses on
the repeated Xorg addresses. On the 3,072-address capacity control the
misses instead rose from 19,712 to 21,504. All totals matched the model.

The full gate additionally checks all 24 four-way recency permutations
and each possible subsequent touch, matching through holes and rejecting
changed bytes. A native self-modification case rotates five MOV immediates
through one PC. Prefix and full-window lookup both recover the retained
fourth version and regenerate the evicted second version. Three stale
prefixes are checked before the fourth version can be reused.

Extra probes per lookup and merged-set conflicts can outweigh reduced
translation. These controls do not establish physical Ubuntu speed,
integrated CPU qualification or guest graphics performance. A future
physical comparison needs matching instruction windows, all input pins,
architectural equivalence, actual emitter and synchronization counters,
elapsed time and guest progress. Keep explicit selection given the
four-way regression when two sets merge.

The full gate also links the four-way executable workload with the
diagnostic counters disabled. This extra control reproduced the four
emitter counts and passed. Host-only selector checks do not link the
execution engine, including on an AArch64 development host.

## Reproduce from the repository root

```sh
python3 -B tests/check_x64_dense_ways.py --host-only
python3 -B tests/check_x64_dense_ways.py
```

For the optional original inputs on the laptop, set `P0` to the stored
project evidence root. The command below uses one logical CPU in WSL.

```sh
g02="$P0/p1-g02-prep-2645-01"
taskset -c 2 nice -n 12 python3 -B tests/check_x64_dense_ways.py \
  --g02-log "$g02/g02-closed-http-evidence-20261219/runner.log" \
  --xorg "$g02/original-xorg-attribution-01/Xorg"
```

The [selected output](controls.txt) includes version strings, component
counts and the completion markers for each QEMU test. Host-only timing
lines are incidental. The runner
objects below were independently compiled before and after the patch
from base `ba947fd741651241e77b2c517922f9c90253cfc9`. Each pair was
byte-identical with GCC 15.2 using the gate's FLAGS, plus ARM where
applicable. Direct has no geometry defines. Wide selects two-way. Dense
adds the dense and diagnostic fixed-cache flags to wide.

| Object | SHA-256 before and after |
|---|---|
| AMD64 direct | `2a2268ed7d9047c709af6ead47a8885a7b21f3c603209c2373ff455bb64cc06e` |
| AMD64 wide | `26c73107643a1a590beb54a660d1176695a26754826e4af23facf16c2688bdec` |
| AMD64 dense | `f3b10fdad4412d2e84f4ff6dcbad36a474a1213e252d0d156923fb90d453c399` |
| AArch64 direct | `643df9e7dbfeaefc45ec5a81784f24ea7dce0b2fbea9bb809406f74e3c7d13f5` |
| AArch64 wide | `a0467e659a44c1aefe09ce12ac15c461a2f4a84299f468db29af298a0131d7d3` |
| AArch64 dense | `c02a47c11720d3c797c40691a3a8abfd2821877241c68cf7f5401a14080e2170` |
