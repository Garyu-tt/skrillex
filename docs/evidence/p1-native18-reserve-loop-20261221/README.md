# Reuse of a single oversized self-branch in the hosted dense cache

This is an isolated AArch64 experiment with generated guest code, fresh paged fetches and the real CPU core. It needs no device, kernel, disk, live data or external services.

## Why this case

* Guest LFENCE and MFENCE go through the system decoder and a sequentially consistent fence in `source/x64_run.c`. They stay intact.
* An ordinary fixed hit already validates code and its arena span in `source/native_code.c`. The same execution context issues ISB. A different context falls back to full synchronization. A counter for synchronized lines cannot tell whether retranslation was avoidable.
* A miss above 4,096 emitted bytes retries in the 65,536-byte reserve. Prior work in `p1-native15-single-plan-20261220` and `p1-overflow-victim-20261220` addressed preflight work and unrelated victims. Here the next identical self-branch can reuse the reserve itself.

The experimental patch is confined to `source/x64_run.c`. The opt-in switch requires dense two-way mode. Within a single leased call, the runner remembers a successful, aligned oversized direct or conditional branch to its own PC, with no data operand. It never publishes that address in the slot table. A normal hit wins. After a normal miss it requires the usual system-mode and instruction-budget match, equal PC, equal available span and a byte-for-byte match of the entire fresh executable view. There is no prefix shortcut for this tag. A miss clears the tag before another emit. A taken hit can repeat. The tag is discarded on exit from the loop or call. No additional executable pages are allocated.

## Replay

From this directory on Linux with Python 3.10+, GNU patch, AArch64 cross GCC and binutils, static cross libc, and qemu-aarch64 installed, point SKR at the LF source snapshot. The runner pins the actual CPU and fixture inputs listed in `run.py`. It copies them to a private temporary directory here, uses one CPU at nice 19, compiles sequentially and compares the default unmodified and patched-disabled runner objects byte for byte.

~~~sh
sha256sum -c SHA256SUMS
python3 -B test_report.py
python3 -B run.py "$SKR" | cmp result.json -
~~~

The saved result pins the compiler and emulator versions. Object hashes, generated lengths and stack frames can change with a different toolchain. The build rejects v2 diagnostics, non-dense, four-way and invalid opt-in values. A disassembly check covers the fixed-hit validation, ISB and fallback path and the linked cache-maintenance helper. The library may select maintenance operations at runtime.

## Results

The two hosted runs under QEMU user-mode Cortex-A57 passed all 17 synthetic cases. Counts are stock → candidate. The controlled direct loop contains twelve ADDs and a short JMP, runs 32 times and finishes on a budget-limited single ADD. Its generated body is 4,952 bytes. The conditional form uses DEC and JNZ followed by HLT.

| Case | Retired | Polls | Emitter calls | Full sync calls | Full sync payload bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Direct | 417 | 33 | 65 → 3 | 33 → 2 | 158,928 → 5,416 |
| Conditional | 449 | 33 | 64 → 2 | 32 → 1 | 172,544 → 5,392 |
| Forced context mismatch | 417 | 33 | 65 → 3 | 33 → 33 | 158,928 → 158,928 |
| Two alternating PCs | 417 | 33 | 65 → 65 | 33 → 33 | 158,928 → 158,928 |
| LFENCE or MFENCE | 449 | 97 | 66 → 66 | 34 → 34 | 158,984 → 158,984 |

Each run compares the generated path with an independent USIR state using the existing paged fixture, checking retired instructions, PC, integer registers, flags, TSC, interrupt shadow, fault fields, page tables, data and code. Across builds we also require identical poll counts and requested executable span bytes. The direct case requested 32,640 bytes in both builds. A separate uncached emission verifies every successfully emitted byte. Slot refusal must preserve bytes. Reserve hits verify the entire saved machine-code body. Counters exclude oracle emissions.

A budget ending exactly on the last branch forces another miss. Changes to a used byte, a speculative tail byte and a remapped page force fresh emissions. Clearing the accessed bit exercises the ordinary update path. NX, unmapping and a cross-page denial reproduce the reference stops. The partial-write test corrupts one reserve byte on the second attempt, demands translation failure after exactly 13 retired instructions, checks the committed reference prefix and requires a fresh emit on restart. Its counters include both attempts. The hosted backend models one context, so the migration case forces a mismatched tag through a linker wrapper.

## Limits and decision

The scratch tag is 1,096 bytes. GCC reports a run_code stack frame of 110,512 → 111,600 bytes. Eligibility checks and copies cost work. The probe counts requested sync payloads, excluding cache-line rounding, barriers on hits and time. There is no wall-time claim, real scheduling test or Ubuntu speed estimate.

The published G08 READY-to-stop interval in `p1-native16-g08-client-20261220/README.md` recorded 3,422,927 retries, 371,821,038 successful emissions and 375,243,965 emitter calls. Even assigning every retry to removable repeats caps direct savings at 0.921% of emissions and 1.825% of emitter calls for that fixed stream. The figures lack PC recurrence. Large blocks may have disproportionate cost. Measure adjacent eligible recurrence and matched end-to-end costs before considering deployment.

The current v2 readers in `p1-native11-g03-profile-20261220/runner_slices.py` and `p1-native15-g07-profile-20261220/cost.py` constrain overflow executions to retries. Reserve hits can break that invariant. A future schema must separately count first reserve invocations, reserve hits and synchronization fallbacks. The experiment deliberately refuses the existing diagnostics profile and leaves its checks unchanged.
