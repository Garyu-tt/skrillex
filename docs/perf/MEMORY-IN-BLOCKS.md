# Memory instructions inside translated blocks (design, not implemented)

## Today
- A memory instruction is always a block of one. The run loop computes the address in C, stages the bytes
  (`stage_data`), hands the emitted code a window (`memory`, `memory_base`, `memory_size`), then writes the
  staged bytes back and invalidates overlapping blocks. Emitted LOAD/STORE only check that window.
- Profile (RESULTS.md, 80M instructions): 5.86M block executions are a lone memory instruction and another
  2.02M blocks end just before one.

## Key simplification
Emitted code handles only the trivial hit. Everything else leaves the block *before* the instruction with the
state of all earlier instructions committed, and the existing one-instruction path executes it. So emitted
code needs no fault delivery, no MMIO, no page walk and no new exception semantics.

A hit means: access inside one 4 KiB page, TLB tag match for this CPL and access kind, page is ordinary RAM.

## Invariants the TLB fill must keep
1. A/D: fill a read entry only when A is set, a write entry only when A and D are set (the slow path sets them).
2. No write entry for a page that was walked as a page table (already true) or that holds bytes of any
   translated block (new: code-page bitmap, set before the block is first executed, dropping write entries).
3. CR0/CR3/CR4/EFER, INVLPG, exception delivery and descriptor stores keep flushing or marking dirty.
4. Plain loads and stores only: no LOCK, no REP, no x87/SSE, no bit strings in the first stage.

## Stages
0. Count forms of memory instructions on the replay workload; pick the first set (expected: MOV r/m loads and stores).
1. Lifter: address computation in USIR (base, index, scale, displacement, FS/GS base). Emitter: inline probe
   and side exit with the retired count of the instructions already done.
2. Code-page bitmap and write-entry exclusion.
3. PUSH, POP, CALL, RET, LEAVE on the same probe (94% of today's interpreted instructions).
4. Block chaining, separately.

## Gates for each stage
- Differential lab multi-instruction cases: page-crossing, unmapped second page, read-only page, store into
  the running block, store into a live page table, MMIO address, FS/GS, CPL 3 against a supervisor page.
- Full host and AArch64 suites.
- Replay benchmark A/B. Deploy to the console only with a measured gain and no behaviour difference.
