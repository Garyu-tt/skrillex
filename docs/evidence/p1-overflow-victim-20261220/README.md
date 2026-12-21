# Preserving an occupied dense slot on overflow

A small opt-in experiment for Skrillex commit `c84b347c01184a3dbbba8d80ca5927938fd53df8`. The [patch](keep.patch) changes one translation unit. [The fixture](probe.c) executes synthetic paged AMD64 blocks through both the reference engine and generated AArch64 code in QEMU user mode with the Cortex-A57 model. There is no guest OS boot, original workload trace, physical result or time measurement.

## Why this test

The G08 post-READY counters give 3,422,935 empty-slot misses and 3,422,927 retries through the dense overflow buffer. The gap of eight suggests a way to test a specific mechanism. No sample identifies a slot or the next access to that victim. In particular, fewer empty slots need not mean fewer translations.

## Two controlled sequences

Both use the same two-way 1,536 × 4,096-byte cache, 64 KiB overflow buffer and exclusive 8 MiB hosted arena. A, B, D and E load a 32-bit value into different registers. C adds one to RAX twelve times. All five PCs select the same set. A and B fill both ways before the first C. Each small block retires one instruction, C retires twelve. The fixture submits each block with its exact budget and a fresh architectural state, keeping the cache session open. It compares all 98 invocations in each trace against USIR reference execution.

* Reuse runs A B followed by 32 repetitions of C A B. A is the least recently used entry when C overflows. Keeping A avoids its immediate regeneration.
* The control runs A B followed by 16 repetitions of C D E C A B. The next two small blocks always need new translations. The retained victim is overwritten without a useful hit.

| Sequence | Option | Retired | Hits | Empty misses | All misses | Successful emits | Emitter calls | Overflow retries | Full sync calls |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Reuse | Stock | 450 | 32 | 34 | 66 | 66 | 98 | 32 | 66 |
| Reuse | Keep | 450 | 64 | 2 | 34 | 34 | 66 | 32 | 34 |
| No useful reuse | Stock | 450 | 0 | 34 | 98 | 98 | 130 | 32 | 98 |
| No useful reuse | Keep | 450 | 0 | 2 | 98 | 98 | 130 | 32 | 98 |

The control changes 32 miss classifications without saving a single emission. Both sequences still perform the original two emitter calls for every oversized block. The experiment changes victim retention only. The table counts the runner's calls to the hosted full synchronization hook. It excludes the separate oracle emissions. Every fixed hit still uses its ordinary execution path with context synchronization.

## Why the old bytes are safe in this revision

The candidate saves only the previous code length while the session's call lease is held. It still clears the entry length **before** calling the emitter. Restoring that length requires all three conditions.

1. A previously valid, aligned length fitting one regular slot.
2. The exact overflow pointer and a size strictly above 4,096 and at most 65,536. In [the dense helper](../../../source/x64_native_fixed_cache_dense.h), only the first call's `OUTPUT_TOO_SMALL` can select this separate area. In [the pinned machine emitter](../../../source/aarch64_emit.c), that status returns after preflight and **before the first output write**.
3. Successful execution, machine status and exit, no exception or cleanup failure, and matching original, pre-execution and post-execution PE identities.

The [runner](../../../source/x64_run.c) keeps the original slot, metadata, PE and victim order. A later access still needs the ordinary fresh fetch, mapping, permission, byte and budget checks. No reserve pointer becomes a cache entry. A failed emission leaves the slot invalid, including a failure after a partial slot write. Ordinary in-slot publication is unchanged. No new arena, validation bypass or wider admission is used.

The safety argument depends on both the no-write preflight contract and the exclusive arena lease. The experiment pins the emitter and dense helper. It does not defend against an emitter that corrupts a slot and falsely reports preflight insufficiency, external writes into the leased arena, or concurrent modification outside the existing ownership contract. A changed emitter needs a new review. The hosted PE model returns zero. The test for another PE edits a metadata tag and cannot establish behavior during physical migration.

## Checks and boundaries

* The script requires the stock and patched-but-disabled AArch64 runner objects to be byte-identical. An invalid option value and a non-dense configuration must fail compilation.
* A linker wrapper compares successful output with an independent full-capacity call to the original emitter. The wrapper checks every byte of the first slot on a size rejection and the untouched tail after each successful write. The snapshot test checks both ways, selected metadata and replacement order before and after overflow. It then replaces the old slot with a distinct 200-byte block. The 200-byte old block, 4,952-byte overflow block and replacement must match across builds. Their hashes appear in [result.json](result.json).
* The paged fixture compares registers, flags, RIP, TSC, retirement, fault details, guest code, data and page tables. Extra cases cover a changed instruction, clearing and recommitting page access bits, NX denial, remapping the same PC and a stale PE tag. Session termination clears both entries.
* Five injected host failures cover a partial slot write, an oversized request beyond 64 KiB, a partial reserve write, a native invocation failure and a failed machine result after invocation. They require zero retirement, no valid victim and a subsequent real miss that regenerates the original bytes. For the direct-write failure, both fixtures mark the second page accessed beforehand because only the native path takes the host failure.
* These short tests deliberately concentrate conflicts. They use the hosted diagnostic XMM configuration, without the full SoftFloat and graphics build. No four-way run, CPU migration, statistical sampling, concurrent session stress or Ubuntu timing was performed. A deployment decision requires a separately controlled workload with unchanged guest behavior and lower total emissions or cost. Reject on any byte or architectural mismatch.

## Offline reproduction

Use a local repository containing the pinned revision, Python 3.10+, GNU patch, an AArch64 GCC toolchain with static libc and qemu-aarch64. The script runs with a single allowed CPU at nice 19. It uses local git archive for only the required CPU sources, headers and paging fixtures. It stages, patches, builds and removes a temporary copy below this directory.

~~~sh
python3 -IB run.py "$SKRILLEX" > repeat.json
cmp result.json repeat.json
~~~

Toolchain versions and object digests are part of the output. A different toolchain can change these identities. The [driver](run.py) records no timing or local paths.
