# Dense emission boundaries under native AMD64 sanitizers

Both dense paths matched the unmodified Native15 stateful emitter on
**66 comparisons per build**. Of these, 30 succeeded and 36 were
rejected. All 18 successful reserve selections used one preflight in
the candidate and two in the stock path. Across this deliberately
boundary-heavy corpus, the totals were 72 and 54 preflights. The sum of
input USIR lengths at preflight entry fell from 23,744 to 19,794.
That sum includes complete input lengths even when validation returns
early. It is not a count of visited operations or elapsed time.

| Machine bytes | USIR operations | Decision | Stock preflights | Single-plan preflights |
| ---: | ---: | --- | ---: | ---: |
| 52 | 2 | slot | 1 | 1 |
| 4,092 | 33 | slot | 1 | 1 |
| 4,096 | 33 | slot | 1 | 1 |
| 4,100 | 34 | reserve | 2 | 1 |
| 4,112 | 35 | reserve | 2 | 1 |
| 65,532 | 450 | reserve | 2 | 1 |
| 65,536 | 451 | reserve | 2 | 1 |
| 65,540 | 451 | reject | 1 | 1 |
| 65,552 | 453 | reject | 1 | 1 |
| 69,632 | 473 | reject | 1 | 1 |

The test builds valid one-value USIR using an i64 constant, repeated
64-bit stores, register writes and dispatch. A store costs 37 machine
words, plus a shared three-word fault exit. Register writes each cost
two words and the immediate supplies one additional word as needed.
The original emitter independently verifies each requested size. These
are artificial USIR programs. Their validity does not establish that the
AMD64 lifter produces those exact blocks on any workload.

Each row covers slots 0 and 1,535 and both 0x00 and 0xff arena fills.
The last slot ends at the reserve. The reserve ends at cache metadata.
Additional cases exercise null program, arena, code pointer, result and
optional statistics, the first invalid index and SIZE_MAX, a late bad
opcode, missing terminator, invalid SSA input, empty program, a valid
unsupported return and exhaustion of the 4,095-value spill limit. The
spill test uses a larger caller-owned instruction array than the
production runner. It directly probes the emitter API.

## Validation

The pinned generator creates independent stock and candidate sources.
The two generated C translation units have separate symbol namespaces
and counters in the same AMD64 process. A third, unmodified emitter
acts as a byte oracle using the expected destination and capacity.
The fixture checks the status, entire result record, chosen pointer,
all 8 MiB of the arena and two 4 KiB guards. The oracle itself must
leave all bytes outside the expected region unchanged. In the sanitizer
build, AddressSanitizer poisons the entire test buffer except the exact
permitted output range during both dense calls. It poisons the entire
buffer on rejection. No AArch64 bytes are executed.

The fixture verifies the preflight counters directly and checks
emitter_calls and overflow_retries when statistics are supplied.
Invalid argument guards enter no preflight. Single-plan reserve use
has zero retries, so stock overflow_retries cannot be used to count
candidate reserve selections. This fixture observes no execution,
publication, cache synchronization, guest behavior or physical timing.

## Reproduction

Use an LF checkout of Native15 commit
4e985fba8565c2a4dc59bc5fed15eabe93185793 and the accompanying
[patch.py](../patch.py). Its SHA-256 is
6e1d819e568c441527edc447b6cca1c65a44a8f1850ef16027ed71590d076379.
Set CHECKOUT to the checkout root and PATCH to that generator file.
Run on Linux x86-64 with Python 3 and GCC with ASan and UBSan support.

~~~sh
python3 -IB run.py "$CHECKOUT" "$PATCH" > repeat.json
cmp result.json repeat.json
~~~

The driver uses one CPU at nice 19, creates temporary files under this
directory and requires identical results from GCC -O2 and GCC -O1 with
AddressSanitizer and UndefinedBehaviorSanitizer. ASan requires a large
virtual address space. The recorded peak resident set was 56,172 KiB
for the driver and its toolchain as reported by GNU time. The recorded
JSON includes compiler and fixture identities, so a different compiler
can change the JSON even with identical outcomes.
