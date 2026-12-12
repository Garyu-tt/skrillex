<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Bounded SPIR-V compute translation

`tools/shader/spirv_compute.py` accepts one externally validated SPIR-V compute
module in the subset below. It derives a GLSL 450 shader from the module's IDs,
bindings, constants and operations, and can invoke UAM offline to produce a
DKSH compute shader.

Current checks cover host translation and Switch cross-compilation. Execution
and readback on a physical Switch are pending.

## Acceptance pipeline

The CLI applies the following gates in order:

1. Read at most 4 MiB plus one byte from the input. An oversized module is
   rejected before any external tool is started.
2. Write those bytes to a private temporary snapshot and run the official
   `spirv-val` executable on that snapshot. Translation consumes the same byte
   string, avoiding a validate-then-reopen race on the input path.
3. Reuse `tools/isa/spirv_decode.py` for the five-word header, byte order,
   instruction framing, word counts and instruction-count limit.
4. Apply the closed semantic subset below. Anything not explicitly recognized
   is an error, including an otherwise valid SPIR-V instruction.
5. Render GLSL 450. With `--dksh`, stage that exact generated source, run
   `uam -s comp`, and check the output signature before publishing either file.

`spirv-val` validity is necessary but not sufficient: the local translator
still refuses every module outside its smaller contract. The Python library
entry points `translate_bytes()` and `translate_module()` perform the local
checks but intentionally do not launch `spirv-val`; acceptance callers should
use the CLI.

## Closed accepted subset

The complete accepted module shape is:

| Area | Required form |
|---|---|
| Header | SPIR-V 1.4 through 1.6; ID bound no greater than 65,536. SPIR-V 1.3 is excluded because its `OpEntryPoint` interface cannot include the `StorageBuffer` variable used by this exact contract. |
| Module model | Exactly `OpCapability Shader` and `OpMemoryModel Logical GLSL450`. |
| Entry point | Exactly one `GLCompute` entry point named `main`. Its interface contains the invocation ID and the declared storage buffers. |
| Execution mode | Literal `LocalSize`; `x` is 1 through 1024 and `y = z = 1`. The one-dimensional restriction prevents different Y/Z invocations from racing on the same X-indexed word. |
| Input | One `Input` `uvec3`, decorated only as `BuiltIn GlobalInvocationId`; only component `.x` may be extracted. |
| Storage | Exactly one output and, optionally, one read-only input. Each `StorageBuffer` contains a one-member `Block` whose member 0 is a runtime array of `uint32`, with `Offset 0`, `ArrayStride 4`, descriptor set 0 and a distinct binding in 0 through 15. The read-only input requires `NonWritable` on its variable or member 0. |
| Types | `void`, unsigned 32-bit integer, `uvec3`, the runtime arrays and one-member structs used by the buffers, matching pointer types, and a no-argument `void` function type. |
| Values | Literal unsigned 32-bit `OpConstant` values and a straight-line expression DAG made only from `OpIAdd`, `OpIMul` and `OpBitwiseXor`. |
| Function | One function with one label, one invocation-ID load and `.x` extraction, and one store. Each storage buffer requires one exact `OpAccessChain`; the input also requires one `OpLoad`. The output may be the exact loaded value or a supported arithmetic expression. |

Both buffers use the same `GlobalInvocationId.x` index. The stored expression
must depend on the input word if a read-only buffer is present, and on the
invocation index if it is absent. Each arithmetic value and non-structural
constant must contribute to the store. GLSL `uint` preserves modulo-2^32 add
and multiply and maps XOR directly. The translator preserves parsed constants,
operand order, operation order, local size and bindings. Numeric SPIR-V IDs
make temporary GLSL names deterministic.

The subset rejects debug/source/name instructions, extensions, extended
instructions, specialization constants, `LocalSizeId`, signed/64-bit/floating
types, other vectors, other built-ins, other descriptor sets, further
buffers, function parameters or calls, multiple functions or blocks,
branches, loops, phi nodes, atomics, barriers, images, samplers, memory-access
operands, loads from the output buffer, multiple stores, dead values and extra
decorations.

Dispatch dimensions and buffer capacity are runtime responsibilities. The
shader assumes at least one 32-bit word in each buffer for every dispatched
global invocation in the X dimension. The runtime supplies non-overlapping
input and output ranges and exactly one workgroup in Y and Z to ensure only
one invocation writes each word.

## Exact storage-arithmetic fixture

`tests/shader/fixtures/storage_arithmetic.spvasm` is original project source.
It uses `LocalSize 64 1 1` and writes, for invocation index `i`:

```text
words[i] = ((i * 0x01020305) + 0x2468ace0) ^ 0x13579bdf
```

This is the same payload checked by the optional Switch GPU smoke experiment.
For one 64-invocation workgroup, that experiment expects all 64 words and the
byte-wise FNV-1a checksum `92650bf6`. Matching source arithmetic and a compiled
DKSH do not replace the experiment's still-pending physical readback.

Assemble and translate from the repository root with official SPIRV-Tools and
UAM on `PATH`:

```sh
mkdir -p ../work/shader
spirv-as --target-env spv1.5 \
  tests/shader/fixtures/storage_arithmetic.spvasm \
  -o ../work/shader/storage_arithmetic.spv
spirv-val --target-env spv1.5 ../work/shader/storage_arithmetic.spv

python tools/shader/spirv_compute.py \
  ../work/shader/storage_arithmetic.spv \
  --glsl ../work/shader/storage_arithmetic.glsl \
  --dksh ../work/shader/storage_arithmetic.dksh \
  --spirv-val "$(command -v spirv-val)" \
  --uam "$(command -v uam)"
```

Omit `--dksh` to stop after GLSL generation; `--uam` is then unused. When
`--dksh` is present, `--uam` may be omitted if UAM is on `PATH` or discoverable
under `$DEVKITPRO/tools/bin`. `--spirv-val` may be omitted only when the
official tool is already on `PATH`. Input, GLSL and DKSH paths must be
distinct.

Inside devkitPro MSYS, generated source can also be checked independently:

```sh
uam -s comp -o ../work/shader/storage_arithmetic.msys.dksh \
  ../work/shader/storage_arithmetic.glsl
```

## Storage input fixture

`tests/shader/fixtures/storage_input_arithmetic.spvasm` uses input binding 1,
output binding 0 and one group of 64 invocations in the Switch experiment.
It computes `output[i] = ((input[i] * 0x01020305) + 0x2468ace0) ^ 0x13579bdf`.
Use `make shader-compute-input` to assemble, validate and lower the fixture,
or `make switch-gpu-spirv-input` to include its UAM output in the Switch test.
The CLI reports `binding=0 input_binding=1` for this fixture.

## Reproducible checks and current evidence

Run the local unit suite with:

```sh
python -m unittest tests.shader.test_spirv_compute -v
```

The 28 tests cover the exact arithmetic lowering, operand-derived variants,
malformed framing, unsupported opcodes, signed types, wrong built-in
components, nonzero descriptor sets, binding and one-dimensional local-size
limits, the SPIR-V 1.4 floor, missing layout, disconnected values, a
non-index-dependent result, a second function, external-validator refusal, the
4 MiB input bound, snapshot identity, UAM's compute arguments and no output
publication after a failed compile or an invalid DKSH signature. Two-buffer cases cover load-to-store
dependencies, direct copies, both allowed `NonWritable` placements, binding
collisions, wrong read indices, read-only stores and unused input reads.

Acceptance in the development workspace used official SPIRV-Tools v2026.1
(`spirv-as` and `spirv-val`) and UAM 1.1.0. The exact fixture produced:

| Artifact | Size | SHA-256 |
|---|---:|---|
| SPIR-V binary | 576 bytes | `924ef17a803fec36d0f1220032a9dfb3b3ee98a6471ad65558292036dec8b93d` |
| Generated GLSL | 464 bytes | `0e8171cb2a64d07269fb7044727c4257e737bc989cdd03b4fe2ce828e9e66020` |
| Generated DKSH | 512 bytes | `96689e67c98eae1735c2c3546cd12b29869a952383e83fbccef51ff9defff754` |

Compiling the GLSL again from devkitPro MSYS produced the same 512-byte DKSH
and SHA-256. These hashes are build evidence for the stated tool versions, not
a stable-format promise across future UAM releases.

The storage input fixture also passed validation using the Vulkan 1.2
environment. UAM 1.1.0 produced a 512-byte DKSH with SHA-256
`28400e251ef2c7c053f897ef2010fc0bc36a996fb9aed84b3a562bbc60f90e83`.
The original fixture still produces the GLSL and DKSH hashes above.

## Primary sources and provenance

The implementation was written for this project and does not copy upstream
implementation code. Its numeric core opcode/enumerant map was checked against
the project's pinned official SPIRV-Headers core grammar. Semantics and binary
layout were checked against the Khronos unified specification; validation and
offline compilation use the official tools:

- [Khronos SPIR-V unified specification](https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html)
- [Khronos machine-readable grammar specification](https://registry.khronos.org/SPIR-V/specs/unified1/MachineReadableGrammar.html)
- [Khronos SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers)
- [Khronos SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools)
- [devkitPro UAM](https://github.com/devkitPro/uam)

UAM documents that shader resource bindings must be explicit, map one-to-one
to deko3d and occupy binding slots 0 through 15; those requirements account
for the translator's descriptor-set and binding restrictions.
