# Universal Semantic IR foundation

USIR is the first additive translation seam beside the legacy interpreter. It
does not replace PE32 loading, Win32 services, the threshold arithmetic path,
or the CPU D3D9 reference renderer. The existing interpreter remains the
differential oracle and the fallback for instructions outside the lifted
subset.

## Representation and validation

`include/skrillex/usir.h` defines a typed, SSA-based program. Value zero is
reserved, result ids dominate their uses, and architectural side effects are
explicit. The current type vocabulary includes integers, floating point,
vectors, addresses, tokens, lane counts, and address spaces. The opcode
vocabulary includes scalar arithmetic and comparisons, register and flag
state, memory, control flow, atomics/fences, floating point, vectors, and GPU
resource/workgroup operations.

Vocabulary is not implementation. The portable executor currently implements
the scalar integer, flag, byte-aligned load/store, dispatch, return, and raise
families reported by `usir_opcode_is_executable()`. Floating-point, vector,
atomic/fence, and GPU opcodes are schema-only and return `unsupported` before
any machine state is changed.

The validator rejects:

- missing program storage and inconsistent SSA/type tables;
- forward or nonexistent SSA references;
- instructions after a terminator or blocks without a terminator;
- value opcodes without results and effect opcodes with results;
- invalid register/flag indices and mismatched operand types;
- non-byte-aligned memory values and invalid address types.

The reference executor uses explicitly portable unsigned formulas for signed
comparison and arithmetic right shift. Undefined flag reads and out-of-range
shifts stop with `USIR_STATUS_UNDEFINED_VALUE`; memory faults do not silently
wrap host addresses.

## Current IA-32 lift

`skr_x86_lift_block()` lifts a bounded prefix of an IA-32 basic block. The
verified no-prefix, 32-bit subset is:

- `MOV r32, imm32`;
- register-register `MOV` (`89`/`8B`, `mod=3`);
- register `ADD`, `SUB`, `AND`, `OR`, `XOR`, `CMP`, and `TEST` forms;
- accumulator-immediate `ADD`, `SUB`, `AND`, `OR`, `XOR`, and `CMP`;
- all short and near `Jcc` conditions;
- short and near direct `JMP`.

The lifter emits explicit CF/PF/AF/ZF/SF/OF updates. Logical operations mark AF
undefined. If an unsupported or truncated instruction follows a successfully
lifted prefix, the block dispatches to that instruction's original guest PC
so the legacy interpreter can resume. If the first instruction is unsupported,
no partial USIR program is returned.

`tests/usir_regression.c` compares the lift and reference executor with the
legacy `step()` path for deterministic sequences, randomized register and
immediate arithmetic, register moves, every Jcc predicate across all relevant
flag combinations, direct branches, and fallback boundaries. These fixtures
cover thousands of synthetic executions; they are not a complete IA-32 claim.

## Conservative optimizer

`skr_usir_fold_constants()` is a deliberately non-neural first optimization
gate. It folds only executable, side-effect-free integer operations whose
result is statically known. It preserves instruction order, SSA ids, effects,
and terminators. Undefined shifts and schema-only operations remain unchanged.
A subsequent liveness pass removes unused non-trapping values and renumbers
their SSA references. It preserves unused flag reads, potentially trapping
shifts and loads, and schema-only operations.

The optimizer is differential-tested before and after folding, including
randomized scalar programs, signed edge cases, flag primitives, state-dependent
values, and a four-input schema-only GPU operation. A future learned model may
propose rewrites, but proposals must pass a separate equivalence gate before
they can enter executable code; model confidence alone is not evidence.

## AArch64 emission and cache

The initial AArch64 emitter produces little-endian AAPCS64 machine code after a
complete preflight pass. Its no-argument scalar mode supports i32/i64 constants,
add/subtract/multiply/and/or/xor, and a single returned value, with SSA values in
caller-clobbered registers. The stateful ABI accepts `UsirMachine *` and lowers
the lifter's i1/i32 register, integer, flag and branch operations. It uses
8-byte SSA spill slots with a 16-byte-aligned stack frame of at most 32 KiB.
The function restores SP on dispatch and undefined-flag exits and returns a
`UsirStatus`.

Both modes reject unsupported opcodes, types, forms, register exhaustion, and
short output buffers without emitting a partial fragment. Expected words are
compared with devkitA64 assembler output. The scalar functions and the stateful
`IA-32 bytes -> USIR -> AArch64 -> UsirMachine` path are executed in the AArch64
Linux/QEMU verification gate and compared with the reference executor.

The block cache keys guest architecture, mode, PC, length, and the exact source
bytes. It owns source and payload copies and uses bounded LRU eviction. The
runtime matches an exact source prefix before native execution and removes
changed entries after interpreter steps that may write guest code. The cache
also offers range-based write invalidation. Range checks are overflow-safe
through `UINT64_MAX`. Callers synchronize the cache if they share it.
`tests/universal_pipeline_regression.c` carries the same lifted `MOV` block
through machine-code emission, exact-byte cache lookup, changed-code rejection,
and overlapping guest-write invalidation.

## PE32 integration

The opt-in path builds and optimizes a bounded block, emits native code and
executes it against a private register/flag state. Successful dispatch updates
the guest state and instruction counter. Calls, returns, memory forms and other
unsupported instructions run through the interpreter. Linux maps writable
memory, then switches it to executable before calling it. The Switch build uses
the public libnx JIT API and continues through the interpreter if JIT facilities
are unavailable. Each execution maps fresh code from cached bytes, so this path
has no measured performance claim.

The QEMU integration fixture loads an original PE32 file, performs arithmetic
and data-dependent branching in native code, hits the cache, overwrites an
instruction immediate through interpreter fallback and exits with code 6 via
the bound KERNEL32 import. All 22 completed guest instructions and the final
state match the interpreter. The translated trace records each block as one
entry with its guest instruction count. The interpreter retains its instruction
trace.

For a Switch CPU check with the synthetic guest, use
`make cpu-fixture` to generate `build/SkrillexCPU-test.exe`. Put that file
and an empty `skrillex-translate.flag` in `sdmc:/switch/`, then launch
`Skrillex-Universal.nro`. Keep the log line for `ExitProcess`, the total guest
instructions, and the native block, hit, and invalidation counters.

Native memory forms, exception delivery, cross-block linking, SIMD/x87,
physical Switch verification and shader translation remain open.
