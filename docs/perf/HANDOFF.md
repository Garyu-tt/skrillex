# Performance track handoff

Tree: `/var/tmp/g15-cache/src`, branch `p1/cache-geometry`, base `fb36311`.
Local commits only; nothing pushed. Numbers: `RESULTS.md`.

## Done

1. **Software TLB** (`x64_run.c`, on by default, `SKR_X64_TLB_ENTRIES=0` removes
   it). Linear page → physical page, one run call. Stale entries are not
   allowed (see the comment in `x64_run.c`): table pages a cached walk read are
   tracked, a guest store into one stops lookups until the next instruction
   boundary. `verify_pte_remap` caught the first version, which lacked this.
   76 KiB static storage, no allocator.
2. **Opt-in profiler** `-DSKR_X64_PROFILE` (`x64_profile.h`): phase ticks, block
   end reasons, interpreted opcodes, code sizes, TLB and promotion counters.
   Single guest CPU only.
3. **Packed code ring** `-DSKR_X64_FIXED_CACHE_PACKED=1` (needs DENSE and 2WAY):
   5120 entries, code packed in a ~2.9 MiB ring in the same 8 MiB arena, blocks
   up to 64 KiB cacheable, hot blocks in the oldest quarter move to the head.
4. **Short fetch for interpreted instructions** (default): 15 bytes instead of a
   960-byte block window.
5. `-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1`: an existing, tested opt-in that
   the production flag set never enabled. Recommended together with 3.

## Not done

- No physical Switch measurement. Before flashing: confirm the Exoboot runtime
  layout takes the extra 76 KiB of `.bss` (`build_linux_direct_runtime.sh` was
  not run), and add the two opt-in flags to the runtime flag set deliberately.
- Block chaining, memory instructions inside blocks, native CALL/RET/PUSH/POP,
  multi-tier JIT, background compilation, lazy flags, register allocation.
- Performance CI gates and per-commit automation.

## Next steps, by expected value

1. PUSH/POP/CALL/RET in native code (16% of instructions are interpreted, 94% of
   them these).
2. Inline TLB lookup in emitted code so a memory instruction no longer ends a
   block (57% of block executions are 1–2 instructions because of memory).
3. Then direct chaining; it needs write protection of code pages in place of the
   per-block byte comparison, plus budget/interrupt exits.
4. Candidates to measure on hardware: the `isb` on every cache hit;
   `skr_usir_fold_constants`/`eliminate_dead_values` are not run on the
   borrowed path (the freestanding check forbids those symbols on purpose).

## Reproduce

Bench tooling: `/var/tmp/g15-cache/bench/` — `mkbench.sh SRC OUT "CFLAGS"`,
`bench.sh BINARY LABEL BUDGET`, `suite.sh NAME SRC`, `fixed.sh SRC NAME "CFLAGS"`,
results in `results/`.

`make check` quirks present in fb36311: tests added by `*.mk` includes after the
`check` rules are not its prerequisites (a clean build fails with "not found"),
and the `--serial-stdin` case in `check-linux-replay` is flaky. `suite.sh` works
around both.
