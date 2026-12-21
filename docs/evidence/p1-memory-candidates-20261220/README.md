# How many full hits could use memory lookahead?

This offline diagnostic measures opportunities on a dense fixed-cache
**baseline**. The production defaults stay unchanged. The G07 interval
after Xorg dispatch had 96,806,611 full hits and 622,158,021 full fetches.
Their ratio of 15.56% does not tell us how often the block ended at a
memory boundary or how many bytes would have been saved.

## Isolated check

Use the public Skrillex tree corresponding to CPU revision
19768100914f53e569cf37faef57a68dd1af2186. Only a temporary directory
beside these files receives the patch. No running guest or logs are needed.
The check uses Linux, Python 3, patch, GCC with UBSan and the AArch64 GCC
front end. It pins the affected source files and runs at nice 19 on one CPU.

~~~sh
python3 -B check.py "$SKRILLEX" | cmp - result.json
python3 -B test_summary.py
~~~

Both two-way and four-way traces cover 17 synthetic cases under AMD64 UBSan.
Each compares an unchanged tree, patched code with the option off, patched
baseline diagnostics and actual lookahead selection. The C fixture uses real
cache publication, matching, prefix tests, selection and replay accumulation.
It models the copied span and A-bit staging. It never executes a guest or
generated code. Six AArch64 syntax checks and four rejected option
combinations exercise the runner and adapter build gates. No ARM executable
was built or timed.

Each trace had 14 paged full hits, of which nine passed the exact lookahead
predicate. Three had an earlier candidate and one did not complete staging.
In the remaining five cases the model avoided 966 copied bytes and incurred
34 extra bytes, for 932 net. A warm 960-byte window with a two-byte block
avoids 943 bytes. Restoring that window after an A-bit update adds 17 bytes.
These are test cases with fixed inputs. They give no estimate of the G07
eligibility fraction, speed or byte savings.

## Measurement contract

The isolated [patch](memory-candidates.patch) adds the build flag
SKR_DIAGNOSTIC_MEMORY_CANDIDATES=1. It requires dense fixed diagnostics and
rejects real MEMORY_LOOKAHEAD in the same runner. The existing full lookup
remains authoritative. The ordinary prefix loop continues to reject memory
boundaries. On a confirmed paged full hit, the diagnostic reuses the actual
lookahead predicate against the requested span. The original full comparison
already covered the proposed prefix, including all 15 bytes after the block.
There is no new guest read, byte comparison, page walk or cache mutation.

An additional memory-candidates version=1 line follows the unchanged
fixed-cache-stats version=2 line when runtime statistics are enabled. Match
final, retired and calls from the same run and reject either overflow.
The [interval helper](summary.py) takes two pairs of numeric field dictionaries
and checks both cumulative values and differences. It expects already
authenticated pairs in order. An absent denominator yields no fraction.

| Field | Cumulative meaning |
| --- | --- |
| paged_full, paged_full_bytes | Baseline paged full hits and their initial bytes actually copied |
| eligible_full | Selected full hits satisfying the exact memory-boundary predicate |
| earlier_way | Eligible hits with an earlier potential memory probe in the same set |
| staged | Eligible hits without an earlier alternative that passed A-bit staging |
| shorter_bytes | Baseline bytes copied minus proposed probe size where no full restoration is required |
| ad_restores, extra_probe_bytes | Restorations and the extra short probes preceding those full fetches |

Use eligible_full divided by hit_full for all full hits or by paged_full
for paged hits. Subtract earlier_way and staged from eligible_full to count
remaining unscored hits. Subtract extra_probe_bytes from shorter_bytes
for a signed estimate on the staged subset. Even when the copied length
equals the probe length, an A-bit update restores a larger **requested**
window after a short fetch. Equal requested and probe lengths need no
restoration.

The byte estimate assumes a stable mapping and unchanged lookup history.
It excludes earlier competing ways, subsequent state changes, converted
misses and additional probes on failed or altered prefixes. Copied executable
bytes alone cannot establish DRAM traffic or CPU time. A matched replay
with real lookahead must check those effects, retirement, faults, budgets,
A-bit state, execution results and elapsed time independently.

Each opt-in statistics object grows from 232 to 296 bytes on AMD64.
Recompile all participating translation units consistently. There is
no per-entry storage. Besides saturating counters and an extra output
line, an eligible hit requires at most one earlier-way check for two ways
or three for four ways. Diagnostic overhead has not been timed.

## Executed cross-check against the opt-in lookahead

A second fixture runs the original baseline, the real lookahead and the
instrumented baseline on a Cortex-A57 model in QEMU 10.2.1. The
[driver](audit_mixed.py) exports the pinned Native16 Git tree into a
temporary directory. It uses the published [mixed fixture](../p1-movlhps-lookahead-20261220/)
with one extra print block for the instrumented build. All three builds
run the bounds and alias tests, remaps, SoftFloat and four exact budgets.
The test records executable-byte requests through the machine RAM span
wrapper. Each row aggregates 128 warm four-instruction calls.

| Code page A bit | Baseline bytes | Counter build bytes | Real lookahead bytes | Predicted saving | Measured saving |
| --- | ---: | ---: | ---: | ---: | ---: |
| Set | 368,896 | 368,896 | 248,192 | 120,704 | 120,704 |
| Cleared each call | 491,776 | 491,776 | 493,952 | −2,176 | −2,176 |

Every eligible hit in the second row needed the 17-byte probe plus a
full restore. In both rows the instrumented build reproduced the
baseline counters exposed by the fixture. The [measured JSON](mixed.json)
has SHA-256 `be0ba8baded58e918d4aab8ba3e3ba600a9878b0594f2101b37afb3fa36f6abc`.
The first wrapper returned 1 after producing the full JSON with empty
stderr. The independent clean rerun captured Python status 0 and zero
stderr bytes, with byte-identical JSON. The first wrapper's status
remains unexplained. No wall time or hardware speedup is inferred.

Use native Linux with the published ARM64 cross compiler, static libraries,
make, Git and qemu-aarch64. The scratch tree is separate from the checkout.
The patch retains empty diff context lines exactly for hash verification.

~~~sh
python3 -B audit_mixed.py "$SKRILLEX" memory-candidates.patch | cmp - mixed.json
python3 -B -m unittest -q test_mixed test_summary
python3 -OB -m unittest -q test_mixed test_summary
~~~
