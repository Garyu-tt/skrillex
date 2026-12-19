# Fixed native cache: direct versus two-way qualification

## Scope and pinned inputs

Prepared from root integration `16f2db06c8233d1fe2f48e735fc47f6ac6863069`.
No production cache code, CPU feature bit, arena layout, default build flag,
active guest or device configuration changed. This commit adds a native count
fixture and registers it in the existing fixed-cache component gate.

Fresh component execution used the frozen source already available on laptop
WSL: `9ace70f9b95ead2a92737a22553479ff3855102e`, tree
`489fbd9debc4ce680751f55ba5e2df3a1c1bd89a`. The local cache header,
`native_code.c`, fixed-cache config and final new fixture match the qualified
files byte-for-byte; other later CPU changes are not relabeled as this source.
No files in the prior `p1-runtime-probe-bbd0941-03` directory were modified.

Full logs, failed fixture attempts, scripts and binaries remain in the unique
`p0/p1-cache-two-way-bbd0941-01` directory on the laptop. Compact raw logs and
the exact compiler/QEMU commands, source hashes and binary hashes are retained
under `evidence/`. Toolchain: GCC 15.2.0, QEMU 10.2.1, Cortex-A57 CPU model.
These are actual generated AArch64 instructions executed by QEMU, not physical
Switch timing measurements.

## Existing implementation and geometry

The two-way implementation already exists behind `SKR_X64_FIXED_CACHE_2WAY`.
Historical qualification is documented in
`docs/P1-NATIVE-CACHE-PREFIX-20261218.md`, including its independent warm A-bit
alias sensitivity control. It was absent from the default `LD16_NATIVE_FLAGS`
and `tests/x64_native_fixed_cache_config.h`.

Both configurations have exactly **128 code slots of 65,536 bytes**, occupying
the existing **8,388,608-byte arena**. The final slot begins at byte 8,323,072.
Two-way uses 64 sets with two slots and adds 64 victim-selection bytes. The
source explicitly asserts the 128-slot geometry and arena capacity.

Changing capacity would require either a larger arena and revised Profile15/16
reservations/contracts, or a smaller per-block emission limit and a new proof
that previously admitted blocks still fit. The observed 552-byte maximum in
this small workload is not such a proof. No capacity change is proposed here.

Lookup, prefix eligibility, fresh execute-permission walks, byte comparison,
A-bit refetch, instruction budgets, exclusive ownership and PE synchronization
remain unchanged. The selector checks both ways, prefers empty slots, otherwise
uses the recorded victim. Successful execution/publication makes the other way
the next victim. Stale victim bytes after a session reset are harmless because
empty entries win. A different PE continues through full synchronization.

Ordinary RAM stores clear the separate zero-entry `SkrBlockCache` in this
profile; they do not erase the borrowed fixed slots. The existing RAM-store
preservation test covers that distinction. Live `native_blocks - cache_hits`
alone should not be treated as a universal emission counter; existing PR #1708
contains separate production miss/emission diagnostics and was not integrated
or reviewed in this lane.

## Fresh validation and observed counts

Both complete existing component gates passed: direct and two-way. Coverage
includes code and PTE/NX mutation, warm executable A-bit aliases, prefix versus
full-window endings, reduced budgets/shadows, page boundaries, leases and
concurrency, all 128 slots, invalid arena bases and simulated PE mismatch.
The final new fixture was then built/run separately with the same compiler
flags plus `--wrap=skr_aarch64_emit_machine`; the updated gate now includes it.
The final registration change passes shell syntax validation.

The fixture executes branch-connected AMD64 loops through real AArch64 code,
compares full guest registers, flags, retirement, code/data RAM and page tables
against reference execution, and counts actual emitter calls with the linker
wrapper. Cache hits and synchronization requests are measured separately.

| Controlled guest working set | Native block executions | Direct hits | Two-way hits | Direct emissions | Two-way emissions |
| --- | ---: | ---: | ---: | ---: | ---: |
| Two hot blocks with the same direct index | 2,048 | 0 | 2,046 | 2,048 | 2 |
| Two distinct direct slots sharing a two-way set | 2,048 | 2,046 | 2,046 | 2 | 2 |
| All 128 direct slots, repeated 64 times | 8,192 | 8,064 | 8,064 | 128 | 128 |
| Three hot blocks in one two-way set | 3,072 | 1,023 | 0 | 2,049 | 3,072 |

These workloads intentionally distinguish conflict relief, unchanged capacity,
and a regression from set pressure. They are representative collision patterns,
not an observed Linux PC trace. Two-way is a qualified explicit candidate; its
benefit for the actual boot remains an empirical question. QEMU wall time is
not used as a Switch performance estimate.

Two fixture construction mistakes were corrected before qualification: a
16-byte-only PC search could not reach all hash indices, and HLT correctly
returns `HALTED` even when its retirement reaches the budget. The failed logs
are preserved. Neither failure required a production change. The final fixture
passed in both configurations and matches its recorded source hash.

## Explicit next-build selection

For the fixed-cache gate:

```sh
sh tests/check_x64_native_fixed_cache.sh
FIXED_CACHE_ASSOC=1 sh tests/check_x64_native_fixed_cache.sh
```

The compile definition is `-DSKR_X64_FIXED_CACHE_2WAY=1`. For the integrated
Exoboot builder, root has added the explicit option **`--native-cache two-way`**;
its default is `direct`. The selector is applied to the exact-source prefix
gate and runtime build and recorded with the unchanged slot/arena geometry in
qualification, manifest and receipt. CPU release qualification remains false.
This lane's narrow read-only review found no blocker in that builder delta.

Independent review by `sse_baseline` found no enablement blocker in selector,
victim updates, prefix priority, PE checks or exclusive ownership. No physical
run, active image, source publication or guest state was modified by this lane.
