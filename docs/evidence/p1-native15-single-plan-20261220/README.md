# Selecting the ARM64 output buffer after one preflight

The dense fixed cache admits 4,096 bytes per slot and has a separate
65,536-byte fallback for transient code. A block which fits only the
second buffer normally passes through stateful emitter validation and
planning twice. In this experiment a successful plan chooses its destination
before the first write. The full size check, input validation, native
synchronization and publication conditions stay in place. The plan lives
only inside one emitter invocation. No production source, build preset
or Switch process was changed.

## Kernel control

Three local AArch64 QEMU user-mode runs used the original Ubuntu AMD64
kernel, the expanded stock initrd, the same read-only compressed base and
independent empty bounded overlays. All stopped at 67,108,864 retired
instructions, 8,194 calls, RIP `ffffffff8140bfe5`. This intentionally
short test stops at the instruction limit. It does not reach disk I/O or
a graphical session. The private control used no GPU, host presenter,
physical serial port, network backend or real-time option.

| Arm | Calls to the emitter | Retry calls | Synchronizations | Fallback executions |
| --- | ---: | ---: | ---: | ---: |
| Sealed Native15 | 127,809 | 32 | 127,777 | 32 |
| Same path with measurements | 127,809 | 32 | 127,777 | 32 |
| Measured single plan | 127,777 | 0 | 127,777 | 32 |

The measured pair covered **49,749,716** bytes of synchronized ARM64 code,
including 147,072 bytes in oversized blocks. Their SHA-256 sequences matched.
Every synchronization contributed the little-endian 64-bit offset from
the arena base, the little-endian 64-bit byte count and the entire code
span, in order. The hash includes reuse of the same address for later
emissions. It excludes native cache hits which did not synchronize code.
The sealed reference did not calculate that hash.

The new path removed **32 of 127,809** preparations, about 0.025% in
this interval. The sum of USIR input lengths at preflight entry changed
from 1,829,101 to 1,822,029. That count measures the submitted lengths.
Validation can terminate early. It gives no direct cost in CPU cycles.
Earlier reference-only stops at 8,388,608 and 33,554,432 instructions
had zero retries among 5,882 and 32,536 successful emissions. They would
have missed this difference entirely.

This test provides no physical timing. In the archived
[G06 physical profile](../p1-native14-g06-profile-20261220/README.md)
there were 9,430,565 retries among 893,196,251 emitter calls across
the 660 paired intervals. The two workloads and binaries differ.
A later target test needs its own build admission, full diagnostics
and matched execution windows. The experiment leaves code-cache
synchronization unchanged.

## Independent checks

The [boundary tests](boundary/README.md) include all three emitter
variants on AMD64 and compare the entire arena even on failure. They
include both exact capacity limits and at least one size above each.
The generated AArch64 bytes are data for those tests. The QEMU control
above executes the translated blocks.

[patch.py](patch.py) pins six files in Skrillex
`4e985fba8565c2a4dc59bc5fed15eabe93185793`. Its generated variants
use a separate `plan-cache-probe version=1` line. The production v2
diagnostic checker requires overflow executions to be covered by retries.
A future integration would need an explicit measurement of successful
fallback selections and an updated diagnostic contract. Reusing the
v2 wire format or treating avoided calls as actual retries would give
incorrect counts.

[compare.py](compare.py) checks all 64 pairs per arm. It validates elapsed
time ordering, the changed emitter fields, the probe-specific row and
the successful execution partition before comparing normalized records
to the premeasured reference digest. The normalized log keeps the guest
registers, progress, all remaining statistics, stop reason, periodic
synchronization counts and final disk results. It excludes the separate
summary row and replaces only the clock readings, two verified counters
and the known diagnostic tag. All three 3,137-byte early kernel
transcripts must match the reference digest. Each final COW must match
the empty control digest. See
[result.json](result.json) for the retained hashes.

## Reproduction on a local Linux AMD64 host

Use a trusted Native15 build and its original build environment. The
private runtime, guest files, dependencies and raw transcripts are
excluded from this directory. The source commit and original binary
are identified in the [physical baseline](https://github.com/Garyu-tt/exoboot/commit/d2bd6466c747e2fbc1e256562ed82cb1d83dcfba).
The [installed1280 control](https://github.com/Garyu-tt/exoboot/commit/36368179c4e234025b56ea8bf9c5bf744c33e79b)
documents the immutable Ubuntu inputs and expansion. This experiment
uses its stock system command line with the newer Native15 binaries.

1. Build on a clean, separate host checkout. Run
   `patch.generate(root, out, planned)` with pathlib.Path arguments for
   the source checkout and a fresh output directory. Set planned to
   False for the instrumented control and True for the single plan.
   Substitute the four returned source paths in the reviewed AArch64 GCC
   command for the integrated executable. Keep the matching generated
   dense header beside the new x64_run.c. Retain all other inputs,
   defines and include paths. Use a fresh output ELF for each arm.
   Neither probe is a deployable artifact.
2. Run each ELF once as in the stock CPU control. Use qemu-aarch64
   (SHA-256 `c5eef910ffe832bf1ac6ef52ea4b2fa050971e10b21027d307a50ce5f87dcd1f`),
   Cortex-A57 and the verified ARM64 loader and libraries. Change the
   retired limit to 67108864, the maximum calls to 16384 and progress
   cadence to 1048576. Keep the guest RAM at 1280 MiB, use fresh logs
   and an independent 128 MiB bounded COW for each run. Each process
   ran at nice 19 on one CPU with a 550-second timeout. The exit code
   was 3 in each case. The reason is checked against the sealed log.
3. Set PLAN_CONTROLS to the parent of reference-67108864,
   counter-67108864 and plan-67108864. Each contains runner.log,
   guest.log, new-stock.cow and status.txt. The actual elapsed times
   change the raw hashes on a rerun. The full-capture test below
   expects the original private recordings and exact hashes.
   Running without PLAN_CONTROLS runs the two public tests.

~~~sh
python3 -B -m unittest -v test_compare
python3 -IB compare.py "$PLAN_CONTROLS" 67108864
~~~

Local executable SHA-256 values for the reference, measured control
and measured single-plan variant, respectively, were

~~~text
507489d03991c78d26452307e45125c7698c2d9495db49ffce10e453e20383f9
5f90b3f0ecfb12b3ee49c54e7e80bce5d39923a12bcc26f4af00dc9555fce9ef
35785cbaa55cb36a2e2510b036b4f3c78f808455d78116201ddb8711223ba59b
~~~
