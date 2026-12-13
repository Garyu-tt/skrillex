# Skrillex

Independent experimental deterministic threshold-graph x86 runtime for Nintendo Switch. No Wine, Latitude, Box64 or installed-title launcher. The game is not distributed with this repository.

Skrillex source is available under GNU GPL version 3 or, at your option, any later version. See [LICENSE](LICENSE) and [third-party notices](third_party/README.md).

## Universal translation foundation

Skrillex can translate a subset of IA-32 PE32 blocks into AArch64 instructions.
The translated path covers 32-bit register, immediate and selected memory
moves, LEA, integer ALU, compare/test and flag updates, and short/near
conditional and direct branches. PE32 tests run generated code under
Linux/QEMU alongside the interpreter. They exercise image, stack, heap and
TEB access, self-modifying code, precise memory faults and the bound
`ExitProcess` import.

The [freestanding AMD64 runner](docs/x64.md) accepts bounded PE32+ and static
ELF64 images. It supports 32-bit and 64-bit register operations and direct
control flow with full-width guest addresses, LEA, and dword and qword MOV
and memory-destination ADD through checked RAM. Both PE32+ and ELF64 map
independent R, RX and RW ranges.
`make x64-fixtures`
builds the synthetic images. Use `--x64` for reference execution or
`--translate-x64` for native AArch64 execution.

The [Skrillex Machine architecture](docs/machine.md) describes the Application,
System and Installation profiles. Its physical address map supports RAM and
MMIO. The system tests run a synthetic AMD64 guest that configures
VirtIO-MMIO, fills a split queue and reads a disk sector through nonidentity
AMD64 page tables. The paged runner updates accessed and dirty bits. The
system test routes the device request to a local xAPIC, enters the guest
handler through its IDT, and returns with IRETQ after the guest's EOI.
Another guest loads its own IDTR with LIDT and handles a page fault by
updating its page table and retrying the faulting instruction after IRETQ.
The system profile also switches guest CR3 between distinct instruction
and data mappings and preserves the active root across budget stops.
The guest can load and read back GDTR, change its ring-0 CS and SS, and
enter an interrupt handler through a different CS. The guest can load the
data selectors and use GDT-backed FS and GS bases. IRETQ checks and restores
the saved selectors.
The guest can load its task register and use a TSS interrupt-stack table.
An IST gate switches the stack at CPL0, and IRETQ restores the prior stack.
With a guest GDT and TSS, CPL0 can return to user code via IRETQ. User
fetches and operands respect U/S permissions, and IRQ or #PF can enter
the kernel on the stack selected by RSP0 or IST.
AMD64 guests can program the fast system-call MSRs and enter and return
through their own SYSCALL and SYSRETQ targets.
The system runner also supports guest FS/GS bases for scalar memory accesses
and lets a kernel switch GS with SWAPGS at its syscall boundary.
Guests can query the modeled CPU capabilities with CPUID and use INVLPG
at CPL0 as an explicit paging invalidation boundary.
Guests can also change CR0 write protection and EFER execute-disable
enforcement while running in the prepared AMD64 system profile.
Deterministic AOT artifacts have a separate verification gate.

On AArch64 Linux, run `make host` and
`build/skrillex --translate path/to/guest.exe`. The interpreter is the default.
On Switch, `make switch` creates `build/Skrillex-Universal.nro`. Create
`sdmc:/switch/skrillex-translate.flag` to opt in on a homebrew environment that
provides the libnx JIT API. The default PE32 input is
`sdmc:/switch/Skrillex-guest.exe`. The PE32 synthetic fixture and the optional
AMD64 flag use their own documented names. Reports go to
`sdmc:/switch/Skrillex-Universal.log`. Physical Switch execution remains to be verified.

`make check check-isa check-shader check-superopt` runs the host suites.
`make check-aarch64` runs the cross-built execution tests under QEMU. The
[USIR notes](docs/usir.md) describe the CPU translation boundary. The
[offline bitwise optimizer](docs/bitwise-rewrites.md) ranks candidate rewrites
and verifies equivalence before writing a proof record.

The [source-certified Neural Linker slice](docs/neural-linker.md) now derives
its graph and dependencies from a fresh x64 lift rather than a caller task.
Exact source certificates carry byte and canonical-USIR digests; reusable
semantic rules are stored separately from physical register/PC bindings. A
persistent scheduler groups two different x86-64 blocks into one semantic
class, performs one counterexample-guided exhaustive proof, reuses the rule
for the second block, and emits a machine-readable progress report. Generated
AArch64 still executes under QEMU and matches the complete USIR machine state.
The frozen three-input held-out benchmark remains 1,166 versus 66 proof-gate
inspections. The admitted scope remains bounded 64-bit bitwise register/flag
dataflow, not a general learned x86 translator.

`make switch-gpu` builds the deko3d compute readback and triangle experiment
with hand-written GLSL. `make switch-gpu-spirv` feeds the same experiment a
compute kernel translated from binary SPIR-V, with offline UAM compilation
into DKSH. `make switch-gpu-spirv-input` adds a separate GPU input buffer
populated by the CPU. The [GPU experiment instructions](experiments/switch_gpu/README.md)
describe all three builds and the evidence to capture on a Switch.

## R46

PE32 loader, guest memory, stack, TEB, isolated heap, import table with synthetic dispatch tokens, partial x86 integer interpreter and partial Win32 process services. Threshold graphs implement integer add/subtract/XOR; multiplication, division, and other operations still use native C arithmetic. Not a full neural implementation of Windows.

R46 used GTA San Andreas as an integration fixture at
`sdmc:/games/Grand Theft Auto San Andreas/gta_sa.exe` and wrote
`sdmc:/switch/Skrillex-R46.log`.

Last verified GTA host trace: R28, 16454 guest instructions, 77 API calls, 214 bound import tokens (not 214 implemented APIs). R28 stopped at x86 BSR (0F BD), implemented in R29. R29–R46 GTA trace has not been verified. Physical hardware confirmed through R16 (2202 instructions, 43 calls).

Limitations: simulated XP-compatible process environment, single-thread critical sections and TLS, fixed 8 MiB guest heap, limited CP1252 and Latin case mapping/classification, no full file system, DLL loader, Direct3D, audio, or full x86 support. Host trace is not a proof of Windows semantic equivalence or game playability. Unknown functions stop execution.

R30 expands width-aware shifts/rotates and 16-bit stack and ALU instructions. CI now compiles public synthetic fixtures and runs ASan/UBSan before generating the ARM64 NRO. Results must be checked before claiming a verified build. The x87 model uses binary64, not full extended precision; SSE and graphics are not implemented.

R31 adds a virtual KERNEL32 module identity and a registry of 75 named API entry points (partial semantics), with LoadLibrary A/W, GetModuleHandle A/W, GetProcAddress and FreeLibrary. Unsupported DLLs/exports fail explicitly; no host DLL loading. A synthetic regression covers direct and thunk calls, stable tokens and failure paths. No D3D9 implementation yet.

R32 introduces an ANSI USER32 model: class registration, virtual top-level window creation with execution of guest WM_NCCREATE/WM_CREATE callbacks, rectangles, and a bounded message queue with guest DispatchMessage. No real host window, renderer, input, child windows, menus or D3D9. A public synthetic fixture checks WndProc execution, message dispatch and rejected creation; results are not yet verified. The last actual GTA trace remains R28.

R33 adds a read-only game resource filesystem rooted at the Switch game directory. Supports CreateFile A/W (read-only OPEN_EXISTING), ReadFile, file size, seek, close, file type and limited attributes/current directory. Rejects parent traversal, other drives, device names and write/create requests. Host access to real resources is disabled; the host fixture uses a temporary synthetic stream. Limits: 64 open files, 1 MiB per read, ASCII names, no directory enumeration, no asynchronous IO, no full Windows sharing semantics.

R34 retains the final 32 executed instructions and register state for diagnosis. R33–R34 fixtures and builds are not yet verified; no new GTA execution count is claimed.

R35 adds an experimental D3D9 COM interface: Direct3DCreate9, guest vtables, one windowed CPU reference device (up to 1920x1080), color-only Clear, BeginScene/EndScene, Present with FNV-1a checksum, and reference counting. Present hashes pixels but does not display them. No drawing, shaders, depth buffer, texture support, native GPU or full COM compatibility. Unsupported methods stop; unsupported device configurations return an error. The synthetic fixture expects 0x91193335 from a 4x3 buffer cleared to 0xff123456; execution is not yet verified. This is not a GTA-rendered frame.

R36 adds SetFVF/GetFVF and DrawPrimitiveUP for pretransformed XYZRHW+diffuse (0x44) vertices, triangle lists/strips/fans, fixed-point edge tests and interpolated ARGB. Reference subset requires rhw=1, no depth, blending, culling or texture sampling. The synthetic 4x3 triangle fixture expects six changed pixels and FNV-1a 0x3d35d94d; not yet executed. No actual GTA frame or screen presentation is verified.

R37 adds optional D16 auto-depth buffer, fixed-point depth interpolation, all eight Z comparisons, ZENABLE/ZWRITEENABLE/ZFUNC and color/depth clear. No stencil or other depth formats. Fixture covers overlapping near/far triangles, depth-write masking and depth-only clear.

R38 adds guest vertex buffer COM objects (32 live, up to 2 MiB each within the 8 MiB guest heap), Lock/Unlock, GetDesc, stream 0 binding, stream lookup and non-indexed DrawPrimitive. Only XYZRHW+diffuse and restricted usage/pool/lock flags; explicit unbind/release before final device release. Index buffers, textures, transform pipeline and Maxwell presentation remain unimplemented. Fixtures for R37–R38 have not yet been executed; last verified GTA trace remains R28.

R39 adds guest INDEX16/INDEX32 buffers, Lock/Unlock/GetDesc, SetIndices/GetIndices, and DrawIndexedPrimitive for triangle lists/strips/fans. Validates the signed base vertex, declared index range, buffer bounds and all vertices before drawing; shared vertices remain in guest memory. Up to 32 live index buffers (2 MiB maximum each, subject to shared 8 MiB heap). This reference path expands the indexed draw into a temporary vertex array; not a GPU cache or measured speedup. Synthetic regression covers both formats, negative BaseVertexIndex and invalid ranges. Build and regression results remain unverified. Textures and native screen presentation remain absent.

R40 adds single-level A8R8G8B8/X8R8G8B8 textures (32 live, up to 1024x1024 within the shared 8 MiB heap), CreateTexture/LockRect/UnlockRect, GetLevelDesc/GetLevelCount, stage-0 binding and sampler states. XYZRHW+DIFFUSE+TEX1 (0x144) vertices use affine fixed-point UV interpolation, point or bilinear sampling (matching min/mag filters), wrap or clamp and diffuse modulation. No mipmaps, compressed formats, perspective correction, other texture-stage operations or GPU presentation. Synthetic fixture includes a 2x2 texture and exact expected pixel colors. R40 is not yet compiled or executed; last verified GTA trace is still R28.

R41 adds DXT1/3/5 (BC1/2/3) block-compressed storage and per-texel decoding including alpha modes, block-row pitch, and partial edge blocks. R42 adds packed mip chains, level-specific descriptors and locks, and explicit managed-texture LOD selection. No automatic derivative-based mip selection, trilinear filtering or generated mip levels. Regression fixtures cover compressed memory sizes, color/alpha interpolation, level offsets and selected-level sampling. Compilation and execution have not been verified. GTA trace remains R28.

R43 adds row-vector World/View/Projection matrices and viewport state, XYZ+DIFFUSE and XYZ+DIFFUSE+TEX1 vertices, and reciprocal-W perspective-correct UV interpolation. Matrix and viewport parameters are bounded; vertices outside the homogeneous clip volume reject the draw rather than performing polygon clipping. No normals, lighting, full fixed-function pipeline or native presentation yet. Synthetic tests cover matrix round-trip, translation, viewport, transformed triangle and perspective interpolation. Local GitHub DNS lookup failed again; compilation and test execution remain unverified. Last verified GTA trace remains R28.

R44 replaces whole-draw rejection of ordinary out-of-frustum XYZ vertices with homogeneous Sutherland–Hodgman polygon clipping against the six D3D clip planes and two bounded reciprocal-W guard planes. Interpolates color/UV at intersections, triangulates the surviving polygon, and confines XYZ rasterization to the viewport. Fully outside primitives produce no pixels; invalid nonfinite vertex data still rejects the draw. Applies to UP, vertex-buffer and indexed paths. Tests cover left and near clipping, interpolated UVs, complete culling and NaN rejection. No full lighting, blending, native screen presentation or verified GTA frame. Local DNS for GitHub and raw.githubusercontent.com returned no addresses; R44 build and execution remain unverified.

R45 adds alpha test, alpha blending with source/destination factors, additive/subtractive/min/max operations and per-channel color write masks. Alpha rejection precedes depth writes. The reference implementation has no separate alpha blending or full D3D render-state coverage. Regression includes alpha discard preserving depth, exact source-alpha compositing and masked channel writes. Local DNS remains unavailable, and combined commit status is empty. Compilation and test execution remain unverified; actual GTA trace remains R28.

R46 adds XYZ+NORMAL and XYZ+NORMAL+TEX1 vertex formats, material state, up to eight directional lights, global and per-light ambient, diffuse Lambert illumination, emissive term and inverse-transpose world normal transformation with optional normalization. Lighting defaults off in this reference subset; no point/spot/specular lighting, material-source selection or full D3D9 state semantics. Regression covers light/material round trips, front/back normals, nonuniform scale, singular matrix rejection and a lit triangle. GitHub combined status and workflow runs are empty for R45; R46 remains unverified. Last verified GTA trace is R28.

R47 implements standard x86 RDTSC (0F 31) with EDX:EAX from the same deterministic 1 MHz virtual counter as QPC, preserving flags. CPUID advertises the TSC bit. This is instruction-count time, not physical ARM cycle timing; no invariant-TSC or synchronization guarantee. Synthetic regression covers low-word rollover, unchanged flags, CPUID and QPC consistency. Based on the photographed R46 hardware stop (second opcode byte appears to be 31, not independently confirmed by text log). No GTA-specific code changes.

R48 implements XADD (0F C0/C1), including 8/16/32-bit operands, register aliasing, memory operands and LOCK memory forms in the single-thread interpreter. Arithmetic uses the existing graph ALU and updates flags. No multi-thread atomicity guarantee. Hardware photograph identifies 0F C1 at 00EFB852; R48 hardware execution remains unverified.

R49 starts ISA Complete with a tracked family inventory and CMPXCHG (0F B0/B1) byte/word/dword, register and memory forms including LOCK memory in the single-thread guest. Graph ALU computes comparison flags; accumulator and destination follow the x86 condition. No guest multiprocessor atomicity or complete ISA claim. See docs/isa-coverage.md.

R50 extends scalar MUL/IMUL/DIV/IDIV to 8/16-bit operands and the 16-bit IMUL register/immediate forms. Narrow quotient overflow and zero divisor stop without altering result registers; architectural exception delivery remains incomplete. Multiply/divide use native integer reference operations, not graph arithmetic. Fixtures cover signed/unsigned results, upper-register preservation, flags and divide failure.

R51 adds SHLD/SHRD 16/32-bit immediate and CL forms, 16-bit BT/BTS/BTR/BTC/BSF/BSR, LOCK memory bit modification, and CMPXCHG8B with optional LOCK. CMPXCHG8B sets ZF and preserves other flags in this reference. Undefined 16-bit double-shift counts above 16 stop; general prefix order and true multiprocessor atomicity remain incomplete. Regression covers shifts, zero counts, flags, signed bit memory offsets, and 64-bit compare/exchange.

R52 implements POP r/m16 and r/m32 (8F /0) and PUSH r/m16 (66 FF /6). POP evaluates ESP-based destinations after increment, preserves flags, validates memory and rolls back ESP on destination fault. Synthetic fixture exercises registers, stack aliasing, POP ESP, invalid groups and destination faults. Physical Switch trace before R52 stopped at opcode 8F, with 17028 guest instructions and 79 API calls. R52 hardware execution not yet verified.
