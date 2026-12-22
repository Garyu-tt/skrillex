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

## Stage 0 result (kernel+initramfs replay, 40M instructions, 5,862,626 memory executions)
| form | executions | share |
|---|---|---|
| load | 2,832,857 | 48.3% |
| store from register | 2,189,236 | 37.3% |
| read operand of ALU | 514,496 | 8.8% |
| widening load | 273,456 | 4.7% |
| read-modify-write | 32,093 | 0.5% |
| store immediate | 20,185 | 0.3% |
| bit string | 303 | 0.0% |

Page-crossing: 17. FS/GS-relative: about 3%. So stage 1 = load, widening load, store (register and immediate),
90.7% of memory executions; ALU read operand second. The workload is kernel boot, not Mesa: recount there
before relying on the order. The run used PACKED_SLOTS=128 (a stress setting); its timing is not a baseline.

## Stage 1a done
`source/aarch64_tlb_probe.h` emits the hit path (at most 11 instructions; table of {tag, addend}).
`tests/aarch64_tlb_probe.c` runs it against a C model (1.6M cases). Not used by the run loop yet.
Next (1b): a {tag, addend} table filled for ordinary RAM pages only, next to the existing TLB;
1c: address computation and side exit (retired count, RIP) in lifter/emitter; 1d: run loop.

## Stage 1b done (off by default)
`-DSKR_X64_INLINE_MEMORY=1` keeps a {tag, addend} table of RAM read pages beside the C TLB; it is emptied
on flush, on `dirty` and when a new table page appears. `-DSKR_X64_INLINE_MEMORY_CHECK` traps at an
instruction boundary if the table holds anything the C TLB does not (a deliberately wrong addend traps).
Passed: 7 paging-related host tests and the 40M kernel replay. Nothing reads the table yet.
The probe inherits the C TLB's keying (page, CPL 3 or not, access kind).

## Stage 1c plan (from the code as it is)
- `lift_block_limit` (x64_lift.c) ends a block before and after an X64_MEMORY instruction. Retirement is
  `lift.instruction_count` and RIP is `next_pc` from the final DISPATCH (x64_run.c, end of the run loop),
  and budget checks use the same count. A block with a side exit must report both itself.
- UsirMachine: append `uint64_t side_exit_retired` and the table pointer at the end, so existing offsets and
  their static asserts stay.
- New effect op GUEST_LOAD(address, pc_of_instruction) with auxiliary = width and index in the block. The
  emitter probes; on miss it stores next_pc = that pc and side_exit_retired = index, then returns OK.
  usir_execute() and usir_opt must treat it as an effect (never removed or moved).
- Run loop: retired = side exit ? side_exit_retired : lift.instruction_count, on every execution path
  (fresh, fixed-cache hit, promoted). A side exit with index 0 must not happen: the lifter keeps a memory
  instruction that starts a block on today's path, so every block makes progress.
- The table pointer passed to a block is an empty table while the TLB is dirty or absent.
- Cache keys do not change: the same bytes at the same pc give the same block for a given build.

## Stage 1c result (2026-12-23, commit 3f32c0d, flag off by default)
Plain reads after the first instruction of a block (flat segment; load, widening load, read-ALU,
CMOV, multiply) stay in the block and leave before themselves on a miss. Host tables are per CPL.
- tests/x64_guest_memory.c: 200000 random runs; leaving before instruction k equals running the first
  k instructions; emitted AArch64 equals usir_execute().
- 12 paging/system tests with -DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_INLINE_MEMORY_CHECK: host and qemu pass.
- 40M-instruction kernel replay on qemu-aarch64 (DENSE, PACKED, LOOKAHEAD, 2WAY): same serial output,
  final registers and RIP with and without the flag; executed blocks 13.93M -> 11.62M (-17%);
  wall time 65.2/68.4 s -> 61.7/61.7 s (about 8%). Not measured on the console or on Mesa code.
Still ending blocks: stores, PUSH/POP/CALL/RET, FS/GS reads, branches.

## Stage 1d: POP, LEAVE and near RET (commit e935597)
Stack reads use GUEST_LOAD; RET also leaves early on a non-canonical target.
Same 40M replay: same serial output, registers and RIP as without the flag. Interpreted POP steps
1.15M -> 0.74M; blocks 11.62M -> 11.32M. Interpreted RET steps did not change at all (1977236):
likely every RET there starts a block (kernel return thunk reached by JMP), which the lifter does not
take. Wall time over five pairs on a busy laptop: flag build faster in each, by 2% to 46% - too noisy
for a single figure. CALL and PUSH (3.1M interpreted steps) still need in-block stores.
