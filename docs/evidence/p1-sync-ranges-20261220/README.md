# Measuring dense JIT synchronization ranges

A pair of synthetic traces produced the same traditional 10,000-call
marker, the same last size of 64 bytes and the same final count. Their
synchronized payloads were **600,004** and **1,319,932** bytes. A periodic
last-size sample cannot recover that difference.

The earlier Skrillex emitter experiment counted full synchronizations,
same-context hits and forced processor mismatches. The collision fixture
already summed bytes. This experiment separates **requested code bytes,
line spans, repeated address coverage and processor-mismatch fallbacks**
inside the hosted dense adapter. It makes no claim about time saved.

## Local check

Use Python 3.10+, Linux, patch, GCC with UBSan, AArch64 GCC and binutils,
static AArch64 libc and qemu-aarch64. The source argument names a public
Skrillex tree. The check pins the relevant files, copies them under a
temporary directory beside the script and patches only those copies.
It uses one CPU at nice 19 and caps virtual address space at 512 MiB.
A tighter 230,000 KiB limit prevented QEMU from mapping the test arena.
No guest image, recorded run or network is needed.

~~~sh
python3 -B check.py "$SKRILLEX" | cmp - result.json
python3 -B test_records.py
~~~

The [results](result.json) cover 16 QEMU Cortex-A57 cases. Four synthetic
workloads ran on the original code, patched code with the option off, and
two enabled builds with different modeled line widths. Each tiny ARM
function writes a unique register value and executes all its code words.
The check verifies machine state, native status and the original diagnostic
markers. It checks the linked instruction stream for the hit-path ISB
and the cache maintenance operations and barriers in the synchronization
routine. It does not count how many hardware operations executed.

| Synthetic trace | Full syncs | Payload bytes | 64-byte line visits | Distinct lines | Revisits |
| --- | ---: | ---: | ---: | ---: | ---: |
| Mixed | 14 | 82,732 | 1,299 | 1,093 | 206 |
| Rewritten short functions | 10,000 | 600,004 | 10,000 | 1 | 9,999 |
| Rewritten wide functions | 10,000 | 1,319,932 | 29,998 | 3 | 29,995 |

Each line column applies to either cache with the chosen 64-byte geometry.
For the mixed trace at 32-byte data and 128-byte instruction geometry the
separate visit counts were 2,591 and 652. A Python oracle enumerates line
numbers independently of the observer's arithmetic.

The mixed trace included 11 new functions totaling 78,500 bytes. Three
forced mismatches of the published processing element (PE) invoked the
ordinary full synchronization path again for 4,232 bytes. A further 128
same-PE hits required no full synchronization. Eight invalid argument or
span attempts were refused before synchronization. The hosted backend
normally returns PE zero. These forced mismatches exercise the fallback
contract only. They do not measure host thread migration.

## Observer contract

[The isolated patch](sync-ranges.patch) adds SKR_DIAGNOSTIC_SYNC_RANGES=1
for the standard hosted dense test arena. Apply the same flags to the
adapter and native code. Alternate test adapters would need to implement
the new fallback callback. SKR_SYNC_DLINE and SKR_SYNC_ILINE are explicit
model widths in bytes, each defaulting to 64. Widths must be powers of
two from 4 through 4,096. There is no system-register read or inference
about the physical target.

The adapter observes a full sync **after** the original clear-cache call.
A separate hook counts an executed fallback on the existing PE mismatch
branch. No guest data, generated instructions, clocks, permission checks
or synchronization barriers enter the calculation. The input is just
the offset and byte length of each completed synchronization. The model
requires the existing exclusive arena ownership and single-writer contract.

The code layouts start at one of 1,536 aligned 4 KiB slots or the single
64 KiB overflow region. No two regions share a modeled line. Each range
is a prefix of its region, so the union equals its longest prefix. The
observer retains one 16-bit maximum in four-byte units per region. Its
total footprint is 3,152 bytes on AMD64 including 3,074 bytes of maxima.
It uses a bounded number of integer operations per full sync, with no
scan on a hit. It scans the 1,537 maxima once at ordinary process exit.
The historical marker and total are retained. The only added output is a
single sync-ranges version=1 record before the legacy total.

* bytes counts payload length on every full sync. large_calls and
  large_bytes describe the uncached overflow region. pe_calls and
  pe_bytes describe executed mismatched-PE fallbacks. For this closed
  fixture, subtract pe_bytes to obtain new-function bytes. Arbitrary
  direct callers may also resynchronize code without a PE mismatch.
* d_lines and i_lines sum per-call line spans. Subtract distinct_d and
  distinct_i to count revisits. distinct_bytes and slots describe the
  lifetime address union, including reuse after an arena reset. The same
  address may hold entirely different code. A revisit gives no evidence
  that synchronization could safely be skipped.
* Require one clean final record, invalid=0, saturated=0 and calls equal
  to the original final count. Reject incomplete or duplicate records.
  Noncanonical offsets or sizes invalidate the model while preserving
  the underlying execution. The fourth workload confirms this behavior.
  A conservative call ceiling prevents every aggregate from wrapping.

AMD64 UBSan tests exercise all 1,537 regions, malformed sizes and addresses,
address wrap, the 65,536-byte endpoint, impossible fallback counts and
counter saturation. Four invalid compiler configurations and three
independent report tests cover build gates and corrupted summaries.

## Limits

Geometry gives touched address ranges. A cache line visit is neither a
measured transfer nor a timed cache maintenance instruction. Real cache
state, implementation-specific paths, instruction synchronization and
barrier costs require separate measurements. The patch leaves guest clock
code, instruction accounting and timer inputs untouched. Extra host work
can still change elapsed time, host-monotonic sampling and external event
ordering. No timing equivalence, performance gain or hardware result was
established. Compare an unchanged build to the opt-in build on a controlled
retirement-clock replay before considering timing-sensitive use.
