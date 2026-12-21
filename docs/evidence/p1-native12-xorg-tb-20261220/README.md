# Exact LRU on the dynamic Xorg help path

Three stock Xorg -help runs under qemu-x86_64 each produced 713078
translation-block starts. This is a PC-only model of QEMU execution.
A QEMU block boundary may be inside a Skrillex block or vice versa.
These measurements do not measure physical speed or cache hit rates.

The test used the original Xorg (2535552 bytes), its ELF interpreter
and a private directory of 56 verified guest libraries. A dependency
check accounted for 33 linked shared objects in addition to the loader
and vDSO. Bubblewrap isolated the test, including networking. Both
ordinary execution and execution with exec,nochain logging returned
0 with empty stdout and 6666 bytes of stderr, matching physical G03
SHA-256 `0efe03b4ce1d1a9c30cee92d07b8c86426b88d3fcb52abeb7ad75423f8a8997b`.

## Cold-start misses on identical streams within each column

| Set index and ways | Run 1 | Run 2 | Run 3 |
| --- | ---: | ---: | ---: |
| Current, 1 | 13762 | 13442 | 13930 |
| Current, 2 | 6112 | 6076 | 7353 |
| Current, 4 | 4529 | 4509 | 4896 |
| Current, 8 | 4180 | 4173 | 4230 |
| Current, 16 | 4168 | 4156 | 4162 |
| Fold10, 2 | 10451 | 11207 | 6118 |
| Fold10, 4 | 4346 | 4620 | 4441 |
| Mixed, 2 | 5855 | 6393 | 6034 |
| Mixed, 4 | 4896 | 4567 | 4531 |
| Page XOR, 2 | 11213 | 5407 | 5261 |
| Page XOR, 4 | 4411 | 4503 | 4330 |
| Fully associative | 4154 | 4154 | 4154 |

Each model has 1536 entries and exact LRU. The current index uses
`(pc >> 1) ^ (pc >> 7)` modulo the set count. Moving to four ways
reduces the miss rate by 0.220 to 0.345 percentage points in this model.
The alternative index ranking changes across runs. With ASLR enabled
both the PC hashes and the order of first-seen renumbered tags varied,
so address layout alone cannot explain the differences.

Each run contained 4113 distinct PCs, of which 2082 occurred once.
The hottest 126 accounted for 90 percent of starts. Additional way
comparisons, code validity, execution permissions, synchronization and
emitter costs are outside the model. The physical run retains two ways.

## Reproduction

Set XORG to the exact original guest Xorg ELF and LIBS to the extracted,
sealed library inventory. The script checks the inputs including the
QEMU and Bubblewrap binaries. The retained result contains aggregate
statistics and digests. Raw address traces are omitted.

```sh
python3 -B -m unittest -v test_xorg_tb
python3 -B xorg_tb.py "$XORG" "$LIBS" --runs 3
```
