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

The conditional flag effects `SET_FLAG_IF` and `UNDEFINE_FLAG_IF`
take an `i1` predicate first. A false predicate preserves the flag and
its definedness. A true predicate writes a defined `i1` value or clears
definedness, respectively. AMD64 variable shifts use these effects to
preserve the incoming flags for a masked zero count.

`ZERO_EXTEND` and `SIGN_EXTEND` take one i8, i16 or i32 SSA value and
produce a wider i16, i32 or i64 value, preserving its unsigned or signed
value respectively. Neither changes architectural state. AMD64
`MOVZX`, `MOVSX` and `MOVSXD` use these operations after reading
widened sources at their original width.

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

Scalar consumers can prepare an executable USIR program once. Preparation
validates it, transfers the program buffers and allocates its reusable SSA
workspace. The prepared object stays valid across runtime faults and is used
by one caller at a time. Both execution entry points share the scalar
interpreter and retain effects completed before a runtime fault.

## Current IA-32 lift

`skr_x86_lift_block()` lifts a bounded prefix of an IA-32 basic block. The
verified no-prefix, 32-bit subset is:

- `MOV r32, imm32`;
- register-register `MOV` (`89`/`8B`, `mod=3`);
- 32-bit memory `MOV` forms (`89`, `8B`, `C7 /0`, `A1`, `A3`) and
  `LEA r32, m` with 32-bit ModRM/SIB effective addresses;
- register `ADD`, `SUB`, `AND`, `OR`, `XOR`, `CMP`, and `TEST` forms;
- accumulator-immediate `ADD`, `SUB`, `AND`, `OR`, `XOR`, and `CMP`;
- all short and near `Jcc` conditions;
- short and near direct `JMP`.

The lifter emits explicit CF/PF/AF/ZF/SF/OF updates. Logical operations mark AF
undefined. If an unsupported or truncated instruction follows a successfully
lifted prefix, the block dispatches to that instruction's original guest PC
so the legacy interpreter can resume. If the first instruction is unsupported,
no partial USIR program is returned. Each memory access occupies a block of
one guest instruction. A preceding native block dispatches to the same PC
before the lifter resolves and isolates the memory instruction.

`tests/usir_regression.c` compares the lift and reference executor with the
legacy `step()` path for deterministic sequences, randomized register and
immediate arithmetic, register moves, every Jcc predicate across all relevant
flag combinations, direct branches, 32-bit effective addresses, relocated
memory windows and fallback boundaries. The verified set is limited to the
forms listed above.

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
values, and a four-input schema-only GPU operation. The independent
[offline bitwise optimizer](bitwise-rewrites.md) rechecks truth-table
equivalence and a direct AArch64 instruction-count bound before saving or
loading a rewrite. The executable passes still use conservative folding and
liveness.

## AArch64 emission and cache

The initial AArch64 emitter produces little-endian AAPCS64 machine code after a
complete preflight pass. Its no-argument scalar mode supports i32/i64 constants,
add/subtract/multiply/and/or/xor, and a single returned value, with SSA values in
caller-clobbered registers. The stateful ABI accepts `UsirMachine *` and lowers
the lifter's i1/i32 register, integer, flag and branch operations plus flat
little-endian i8/i16/i32/i64 loads and stores addressed by i32 or i64 values.
The backend rejects full-width guest address wrap. Every access
checks the backing pointer, guest base and full access width before touching
memory. It uses 8-byte SSA spill slots with a 16-byte-aligned stack frame of at
most 32 KiB. Every dispatch, undefined-flag exit and memory fault restores SP
and returns a `UsirStatus`.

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

The native execution boundary also has an opt-in freestanding AArch64 backend
for a platform-owned executable arena. A build must provide the exact base and
size with `SKR_NATIVE_CODE_BARE_METAL_BASE` and
`SKR_NATIVE_CODE_BARE_METAL_BYTES`; bytes outside that span or at an unaligned
address are rejected before invocation. The backend does not allocate, take
ownership, or manufacture an executable mapping. It executes only trusted
emitter output already written inside the bounded arena, cleans the written
lines to the point of unification, invalidates the corresponding instruction
lines, and issues full-system barriers before entry. The platform integration
must reserve and map the arena executable and must serialize writers. Prepared
mapping ownership remains unavailable in this mode, so a later bare-metal
translation-cache integration needs an explicit borrowed-lifetime contract.

## PE32 integration

The opt-in path builds and optimizes a bounded block, emits native code and
executes it against a private register/flag state. For a memory block the
runtime locates the entire access in the guest image, stack, heap or TEB and
copies those bytes into a temporary window. Successful dispatch updates the
guest state and instruction counter. A successful store also publishes those
bytes and invalidates cached blocks overlapping the write. A fault or native
execution failure discards staged changes and resumes at that instruction in
the interpreter. Calls, returns and other unsupported instructions run
through the interpreter. Linux maps writable
memory, then switches it to executable before calling it. The Switch build uses
the public libnx JIT API and continues through the interpreter if JIT facilities
are unavailable. Each execution maps fresh code from cached bytes, so this path
has no measured performance claim.

The QEMU integration fixture loads an original PE32 file, performs arithmetic
and data-dependent branching in native code, hits the cache, overwrites an
instruction immediate through interpreter fallback and exits with code 6 via
the bound KERNEL32 import. All 22 completed guest instructions and the final
state match the interpreter. The translated trace records each block as one
entry with its guest instruction count. A second version overwrites the same
immediate with native `C7 /0` and also matches all 22 guest instructions. A
separate fixture exercises unaligned stack, heap and TEB accesses, then
crosses the upper image boundary and verifies that the load preserves its
destination register and stays at the faulting guest PC. The interpreter
retains its instruction trace.

For a Switch CPU check with the synthetic guest, use
`make cpu-fixture` to generate `build/Skrillex-memory-test.exe`. Copy it
as `sdmc:/switch/SkrillexCPU-test.exe` and put an empty
`skrillex-translate.flag` in `sdmc:/switch/`, then launch
`Skrillex-Universal.nro`. Keep the log line for `ExitProcess`, the total guest
instructions, and the native block, hit, invalidation and memory counters.

Native memory forms beyond the listed MOV subset, guest exception delivery,
cross-block linking, native SIMD/x87 and physical Switch verification remain
open.


## Caller-owned USIR program storage

`usir_program_init_borrowed()` initializes a program over two caller-owned arrays: instruction storage and value-type storage. Treat the following as the lifetime and ownership contract:

- Both arrays must be empty, writable, and non-overlapping when initialization begins.
- Both arrays must remain alive and at stable addresses until the program is freed or otherwise no longer used.
- A borrowed array must not be shared with another live `UsirProgram`, and the caller must not mutate it while the program is in use.
- `usir_program_reset()` clears the program while retaining the borrowed buffers and their capacities.
- `usir_program_free()` resets the program but does not release caller-owned memory.
- Emission beyond either declared capacity fails; the borrowed path does not grow either buffer.
- A failed initialization must leave the destination program unchanged. Initialize only a new or already-freed program.

These are caller obligations, not a claim that arbitrary overlapping or concurrently-mutated buffers are made safe by the API. Keep storage ownership explicit at the call site and use separate backing arrays for each live program. The public declarations in `include/skrillex/usir.h` remain the authoritative API signature.
