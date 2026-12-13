# Skrillex architecture and migration boundary

This document describes the audited R51 baseline at `origin/main`
(`f22fefe`, "Accept R51: bit operations and ARM64 build passed") and the
intended migration toward a universal binary translator. It deliberately
separates code that exists from code that has been verified, and both from
future architecture.

## Verification vocabulary

The following terms are not interchangeable:

| Term | Meaning |
|---|---|
| Present | Source exists and can be inspected. This makes no correctness claim. |
| Synthetic host verified | A public fixture ran on the host and checked a bounded behavior. |
| Sanitizer verified | The synthetic host fixture also ran with ASan and UBSan. |
| Switch build verified | The AArch64 NRO compiled and its container/header checks passed. This does not mean it ran on a Switch. |
| Switch hardware verified | The NRO ran on a physical Switch and the stated result was observed. |
| Workload verified | The named guest workload reached a recorded, reproducible point. |

The R51 acceptance history records host regressions, sanitizers, and a native
NRO build. The last documented GTA San Andreas host trace is R28 (16,454 guest
instructions and 77 API calls), while physical hardware is documented through
R16. Later source and build acceptance must not be reported as a later GTA or
hardware result without a new trace.

## Audited R51 components

The baseline is intentionally small: `source/main.c` contains the runtime and
`tests/regression.c` includes that implementation directly to exercise private
state.

| Component | Current boundary | Evidence level |
|---|---|---|
| Threshold arithmetic | Bit-level threshold gates implement XOR, 32-bit add, and subtract. Some ALU and address operations use them; AND/OR, multiply/divide, and floating point still use native C operations. | Synthetic host and sanitizer fixtures; included in the Switch build. |
| IA-32 interpreter | Hand-written, partial PE32-era IA-32 decoder/interpreter with ModRM/SIB, a restricted prefix model, integer families, bounded REP strings, partial x87, virtual CPUID/TSC, and explicit stops for unsupported operations. | Instruction-specific synthetic fixtures; no complete-ISA claim. |
| PE32 loader and guest memory | Loads bounded i386 PE32 images and sections, binds imports to synthetic tokens, and provides image, stack, TEB, and an 8 MiB guest heap. | Older workload trace plus bounded synthetic runtime fixtures. Relocations, PE32+, protection faults, TLS callbacks, and general DLL loading are absent. |
| Win32 reference services | Partial KERNEL32 and USER32 services, heap/TLS, single-thread critical sections, virtual time, CP1252/locale helpers, guest window callbacks, a bounded message queue, and a read-only resource filesystem. | API-specific synthetic host fixtures. Export registration is not proof of complete API semantics. |
| D3D9 reference path | Guest COM-like objects, CPU color/depth buffers, vertex/index buffers, raw and DXT textures, transforms, clipping, rasterization, depth, blending, and directional fixed-function lighting. | Deterministic CPU framebuffer fixtures. `Present` hashes memory; it does not display a GPU-rendered frame. |
| CI/build gate | Strict C11 host builds, public regressions, ASan/UBSan builds, and a devkitA64/libnx NRO build. | Build workflow and R46-R51 acceptance commits. |

`docs/isa-coverage.md` is an honest manual family inventory. It is not a
generated encoding count or a claim that every form in a listed family works.

## Explicit non-components at the audited baseline

R51 does **not** contain:

- a machine-generated ISA database or pinned specification importer;
- a decoded-instruction API independent of execution;
- a universal semantic IR (USIR);
- a basic-block lifter or optimizer;
- an AArch64 code emitter, translation cache, or safe code invalidation;
- PE32+, x86-64, ARM, PTX, SASS, GCN/RDNA, SPIR-V, DXBC, or DXIL frontends;
- a GPU shader translator or a deko3d/Mesa/Nouveau runtime backend;
- a real GPU compute dispatch or GPU-rendered triangle;
- a trainable neural optimizer, learned cost model, equivalence database, or
  proof gate for learned rewrites;
- complete Windows threads, exceptions, module loading, graphics, audio, or
  input.

Compiling the interpreter itself for AArch64 is not x86-to-AArch64 binary
translation. Likewise, the threshold-gate arithmetic is not by itself a
neural translation system.

## Universal foundation implemented on this branch

The audit above describes the preserved R51 reference baseline. This branch
first incorporates the pending R52 stack-form work, then adds the following
modules beside that baseline:

| Module | Implemented boundary | Evidence on this branch |
|---|---|---|
| Pinned x86 inventory | Standard-library importer for Intel XED revision `65b44abb914477fa25fbe78f0dcc6abd4d6586f1`; repeated fields and provenance are preserved; stable entry IDs do not depend on path/line or classification metadata. The committed base summary covers 1,234 entries; an all-config catalog is an uncommitted build artifact. | 16 importer/schema/evidence tests, deterministic regeneration, source-revision check, and stale-summary check. |
| Evidence overlay | Exact entry IDs carry independent decode, semantics, translation, and verification states for supported IA-32 and AMD64 forms. | Schema rejects unknown IDs, missing evidence, repository escapes, and stage overclaims. |
| USIR | Typed SSA, explicit registers/flags/memory/control effects, validator, and portable scalar reference executor. Float/vector/atomic/GPU vocabulary is schema-only and rejected before state mutation. | Strict GCC/Clang, ASan/UBSan, memory/validator boundaries, and signed-width edge cases. |
| IA-32 lifter | Bounded no-prefix 32-bit MOV, LEA, integer ALU/compare/test, all short/near Jcc, and direct JMP, with legacy-dispatch fallback. | More than 6,000 deterministic/randomized comparisons with the legacy interpreter, including all relevant Jcc flag combinations and relocated ModRM/SIB effective addresses. |
| Safe optimizer | Constant folding and liveness for non-trapping scalar values. Observable effects, failure paths and terminators stay in order. | 1,024 randomized before/after programs and targeted state, failing-shift, undefined-flag and schema-only tests under ASan/UBSan. |
| AArch64 backend | Scalar no-argument i32/i64 arithmetic plus a stateful `UsirMachine *` ABI for i32/i64 register and control operations, flags and checked flat-memory access. It uses a bounded aligned spill frame. | Exact words matched with devkitA64 tools. Thousands of generated blocks executed under AArch64 Linux/QEMU and compared with the reference executor. |
| Translation cache | Architecture/mode/PC and exact guest bytes. Bounded LRU eviction, range invalidation and revalidation after interpreter fallback. | Unit boundary and ownership tests plus a self-modifying PE32 fixture. |
| PE32 integration | Opt-in native blocks and interpreter fallback. Isolated native MOV instructions stage accesses to the image, stack, heap and TEB and publish successful writes with overlapping cache invalidation. | Synthetic PE32 runs under QEMU with a hit, native self-modification, recompilation, and matching state after 22 guest instructions. A fault test preserves the destination register and an injected failure preserves guest memory and cache state. |
| AMD64 translation | Freestanding PE32+ and ELF64 images with protected data and zero-filled BSS, checked dword/qword MOV and full-width control flow. | Both formats read R data, write into RW BSS and return full-width values under QEMU. A terminating loop checks cache reuse. |
| Skrillex Machine | RAM/MMIO address map, four-level AMD64 paging with guest CR3, INVLPG, CR0.WP and EFER.NXE, synthetic CPUID, single-vCPU xAPIC, guest IDT/GDT/TR, CPL0/CPL3 entry and return, FS/GS memory addressing, modern VirtIO-MMIO and a read-only block handler. | Guests select code from CPUID results, handle a routed disk IRQ, control write protection and execute-disable checks, and switch GS in their own syscall handler. Tests cover GDT validation and rollback, cross-page faults, resume and HLT wakeup. |
| AOT entry artifact | Versioned AMD64 entry block with exact guest source bytes and emitted AArch64. | An x86 host writes the artifact and the AArch64 CLI verifies it by reproducing the exact bytes. Mutation and truncation tests exercise the verification gate. |
| Offline bitwise rewrites | A trained pairwise perceptron ranks rewrites involving three bitwise operations. An independent exhaustive truth-table check and direct AArch64 operation count gate persisted records. | The factoring fixture proves all eight assignments and reduces the direct count from three to two. The C runtime still uses conservative folding and liveness. |
| Neural Linker slice | A fresh x64 lift produces a field-wise certificate with exact-byte and canonical-USIR SHA-256, effect-aware dependencies, bounded bitwise graph and structured deferral reason. Versioned knowledge v2 separates reusable proved rules from exact PC/register source bindings; a persistent evidence-only scheduler groups semantic classes, records deferred work and publishes an integrity-sealed report. The contextual perceptron only ranks candidates; exhaustive proof and fresh C certificate verification retain execution authority. | All one-operation semantics are held out at every supported arity; the frozen three-input suite reduces ranked proof-gate inspections from 1,166 to 66. Two different x86 blocks map to one semantic class and one proved rule, so the second binding needs zero new proof-gate inspections. The three-to-one rewrite matches full USIR state on the host and executes as emitted AArch64 under Linux/QEMU. |
| SPIR-V tools | Pinned core JSON grammar, binary framing decoder and a validated straight-line compute subset lowered to GLSL. The two-buffer form reads from a separate input SSBO and writes to the output SSBO. | 893 catalogued opcodes. The official assembler and validator cover both fixtures, which compile to DKSH through UAM. |
| Maxwell hardware probe | A deko3d program dispatches a compute shader, checks fenced SSBO readback, and submits a triangle. It builds with hand-written GLSL or either SPIR-V fixture. The two-buffer version fills its input on the CPU and checks every output word. | All three variants cross-build with the Switch toolchain. Physical execution is pending. |

The interpreter is the default PE32 execution mode. The AArch64 mode is
available as an opt-in and provides a fallback on unsupported instructions or
failed native execution. [Current USIR and runtime boundary](usir.md).
The [Machine and execution profiles](machine.md) describe Application, System
and Installation Mode, including host and guest device boundaries.

## Preservation boundaries

New architecture must be introduced beside the working reference path before
replacing it.

1. Keep the legacy `step()` interpreter available as a differential oracle and
   unsupported-instruction fallback until an equivalent translated path is
   verified.
2. Preserve the guest-visible register, flag, memory, stack, TEB, import-token,
   and callback behavior exercised by `tests/regression.c`.
3. Preserve deterministic PE32, Win32, filesystem, and D3D9 fixtures. Refactors
   must not silently replace missing behavior with successful stubs.
4. Preserve CPU D3D9 as a reference renderer until target-GPU output is
   compared against it; do not describe the CPU renderer as the final GPU
   implementation.
5. Keep generated data out of hand-written semantics. Every generated artifact
   must record its upstream project, pinned revision, generator version, and
   license provenance.
6. Land migrations in small instruction families with explicit status rather
   than switching all execution to an unverified new decoder or backend.

The direct inclusion of `source/main.c` by the regression suite is a temporary
test seam, not a desirable long-term module boundary. Extracting libraries must
retain an adapter for the existing fixtures until equivalent public tests exist.

## Target CPU pipeline

The intended CPU path is:

```text
pinned open specifications
        |
        v
offline importers -----> reproducible generated ISA inventory
        |                     encoding, operands, widths, features,
        |                     flags metadata, exceptions, provenance
        v
architecture frontend -> DecodedInstruction
                              explicit operands and side effects
        |
        v
USIR builder ----------> typed, architecture-independent semantic graph
        |                     registers, flags, memory, control flow,
        |                     vectors, atomics, traps, GPU effects
        +-----------------------------+
        |                             |
        v                             v
reference executor              verified optimizers
        |                             |
        +---------- differential -----+
                                      |
                                      v
                                AArch64 backend
                                      |
                                      v
                          block cache and safe invalidation
```

### Generated specification layer

Intel XED is the preferred first source for x86 encoding/form inventory. Its
data is suitable for opcodes, operand forms, attributes, and legality, but it
is not a complete operational-semantics oracle. LLVM TableGen can supply
register, instruction, encoding, feature, and scheduling descriptions for
several targets. Ghidra SLEIGH/p-code and Remill are candidates for semantic
cross-checking and offline import, not immediate mandatory Switch runtime
dependencies.

Generated records should distinguish at least:

```text
missing -> decoded -> semantic -> reference-verified
        -> translated -> target-verified
```

An instruction family must not advance merely because its mnemonic is present
in a table.

### Decoded instruction and USIR

`DecodedInstruction` should contain bytes consumed, architecture/mode, form ID,
typed operands, register and memory access, prefix/feature requirements, and
declared exceptional behavior. It must not mutate guest state.

USIR should make effects explicit:

- integer and floating-point widths;
- vector lanes and masks;
- register and flag reads/writes;
- address spaces, loads, stores, and ordering;
- conditional and indirect control flow;
- atomics and barriers;
- traps/exceptions;
- GPU workgroup, texture, and resource operations where applicable.

The first migration slice should be a small, already tested group such as
`MOV`, `ADD`, `SUB`, `XOR`, `CMP`, `Jcc`, and `RET`. Run the same initial state
through the legacy interpreter and `decode -> USIR -> reference executor`, then
compare registers, defined flags, memory, next PC, and fault state. Only after
that equivalence gate should the same USIR subset reach the AArch64 emitter.

The AArch64 backend must add a block cache only with explicit guest-PC/state
keys and a reproducible invalidation test for writes to translated code.

## Target GPU path

GPU translation, API emulation, memory/resource management, and command
submission are separate layers and must remain separable.

### First target-hardware proof

The shortest verifiable Switch path is:

```text
known GLSL or SPIR-V -> GLSL -> host UAM compile -> DKSH/Maxwell code
                   -> deko3d resources and commands
                   -> physical Tegra X1 execution
                   -> buffer readback / deterministic image evidence
```

The [compute translator](spirv-compute.md) builds a DKSH module for a bounded
binary SPIR-V compute kernel. The [deko3d test](../experiments/switch_gpu/README.md)
can use that module or the original GLSL and runs both against the same CPU
oracle. The physical gate records checked compute readback and a displayed
triangle.

### Longer-term translator

For broader SPIR-V support, DXBC/DXIL and other shader inputs, one candidate
is frontend normalization to Mesa NIR followed by the Nouveau NAK compiler for
Maxwell-class code generation, with deko3d handling Horizon/Tegra X1 resources
and submission. Mesa NVK itself assumes a Linux DRM/kernel environment and is
not a drop-in Horizon runtime.

NAK/NIR extraction carries substantial Rust, NIR, and Mesa integration cost.
It should be evaluated as an isolated compiler component with pinned upstream
tests. The older Nouveau compiler and UAM remain useful GM20x reference
implementations. CPU execution of shader semantics is useful as a differential
oracle but is not an acceptable final GPU backend.

## Verification gates

Every claim must name its gate and artifact.

| Gate | Required evidence | What it does not prove |
|---|---|---|
| Generated inventory | Clean regeneration from pinned sources; stable diff/hash; schema validation; provenance manifest. | Correct operational semantics. |
| Decoder | Boundary, prefix, operand, and invalid-encoding fixtures; comparison with an independent decoder where licensing permits. | Correct execution. |
| USIR semantics | Differential tests against native x86 when safe, the legacy interpreter for its verified subset, and independent semantic references. Defined and undefined flags must be separated. | AArch64 code generation or performance. |
| Optimizer | Mathematical/SMT equivalence where applicable plus differential randomized tests; rejected transforms remain out of executable code. | Correct unmodeled exceptions or concurrency. |
| AArch64 backend | Reference-executor parity, ABI/state preservation, branch/fault tests, cache invalidation, and execution on AArch64. | Switch integration unless run there. |
| Host runtime | Strict builds, unit/integration fixtures, ASan, and UBSan. | Switch execution. |
| Switch build | Reproducible NRO plus artifact/header/hash checks. | Physical hardware execution. |
| Switch CPU hardware | Recorded target run of translated synthetic blocks and PE fixture. | GPU execution or a game milestone. |
| Switch GPU hardware | Compute readback and rendered-image evidence produced by deko3d commands on the GM20B. | General shader/API compatibility. |
| Workload | Versioned legal input, trace, stop reason, counters, and reproducible build ID. | Support beyond that exact path. |

ASan/UBSan and Switch-build gates should remain mandatory for each accepted
increment. Target-only behavior requires a separately recorded hardware gate.

## Source and licensing provenance

Skrillex's own code is licensed under GNU GPL-3.0-or-later. The
[third-party inventory](../third_party/README.md) records current dependency
roles, original notices, and the per-file review required for future imports.

Primary sources considered for the architecture are:

- [Intel XED](https://github.com/intelxed/xed) — Apache-2.0; x86 encoder,
  decoder, and datafiles.
- [LLVM TableGen](https://llvm.org/docs/TableGen/) and
  [TableGen backends](https://llvm.org/docs/TableGen/BackEnds.html) — LLVM is
  Apache-2.0 with LLVM exceptions.
- [Ghidra SLEIGH](https://github.com/NationalSecurityAgency/ghidra/blob/master/Ghidra/Features/Decompiler/src/decompile/cpp/sleigh.hh) — Ghidra's primary
  license is Apache-2.0, with secondary licenses that require per-component
  review.
- [Remill](https://github.com/lifting-bits/remill) — Apache-2.0; machine-code
  semantics lifted to LLVM bitcode.
- [Mesa license information](https://docs.mesa3d.org/license.html) — mostly
  MIT, with per-file SPDX/licensing requirements.
- [NVK/NAK documentation](https://docs.mesa3d.org/drivers/nvk.html) and
  [hardware/source references](https://docs.mesa3d.org/drivers/nvk/external_hardware_docs.html).
- [deko3d](https://github.com/devkitPro/deko3d) — Zlib; low-level Switch/Tegra
  X1 graphics API.
- [UAM](https://github.com/devkitPro/uam) — Switch GM20x offline shader
  compiler; its own files and imported Mesa/Nouveau files have distinct
  provenance that must be retained.

Prefer using large upstream systems as pinned host tools or semantic oracles
before copying them into the runtime. Only generated outputs and runtime
components with an explicit size, license, and verification rationale should
enter the Switch artifact.
