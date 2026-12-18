## Current physical state — S32 STOPPED, S33 preparation

S32 ended2026-12-18T20:53:18Z, raw143, after identity-checked SIGTERM of
runner18197/start7821507. This was an intentional stop before /init because
the independent stock hosted probe reproduced glibc rejection from the same
unknown CPUID vendor. It is not a physical observation of that later rejection.
S32originalroot/base/kernel/initrd remain unchanged; full sample and COW are
being sealed and copied to the laptop. First export attempt was invalid20-byte
gzip because this BusyBox tar lacks-T; preserve failedexport-final-01. Second
export uses explicit filenames underexport-final-02/port26368, TTL900.
Root sole USBoperator; last queued command0071. No guest currently running.

The original-byte loader witness reproduces unknown-vendor skip ofCPUID1:
raw/usable stayzero andISA0. Experimental GenuineIntelvirtualCPU fix542bfa2
passes the same originalbytes with unchanged0780a171 mask andISA1. Default
CPUID .text remains byte-identical. Full initializer witness integrated51fe776;
new native build must run its AArch64 gate. Intelkernelpaths require0x8b revision0
and architectural#GP for unsupportedMSR probes; repo_state owns these fixes.
No whole-guest restart until these controls and sealed new runtime are ready.

## Active S32 and next candidate — 2026-12-18 20:44 UTC

Physical S32 remains the frozen runtime remote9ace70f9 / tree489fbd9d,
started20:23:19UTC, runner18197 starttime7821507 under supervisor17738.
At20:41:22UTC it reached596864332 retired and the kernel clocksource switch;
no guest frame or KDE acceptance yet. Do not relaunch or modify its inputs.
Exoboot HANDOFF.md owns current transport, log reader and image identities.

Next candidate at91674e6 combines precise SSE moves/permutations, guarded
REP STOS batching and checked page-table entry loads. Combined CPU profile
passed STOS, system MMU controls, SSE moves, permutations and startup suites.
The generic MMU regression incorrectly assumed all admitted CR0 bits are set
by Linux MP/AM input and rejected diagnostic CR4 bits. Test expectations are
now profile-aware with explicit EM/TS and OSFXSR/OSXMMEXCPT roundtrips;
production code is unchanged by that fix. Both default and diagnostic MMU
suites pass. Original failing result and fresh logs are preserved under
/workspace/scratch/bbd0941aa1fa/validation/next-candidate01.

# Skrillex × Exoboot continuation — 2026-12-18

## Coordinator checkpoint

Goal: unchanged x86-64 Linux, real KDE/input/GPU on actual Nintendo Switch.
Root Proshka is sole physical USB operator; preserve A slot/common IPL/SD and
accepted S27 shell. Original S31 glibc ISA panic and the honest-CPUID no-FPU
hosted run are complete. Do not repeat their unchanged builds.

Current CPU freeze: remote `9ace70f9b95ead2a92737a22553479ff3855102e`,
local `202587a4f64d4877f4130fce7e9eeb57e80f3e6d`, exact tree
`489fbd9debc4ce680751f55ba5e2df3a1c1bd89a` in PR1704. All CPU component
changes below plus SSE scalar/packed conversions, integer lanes, permutations
and floating bitwise/unpack/masks are integrated. Combined host controls pass;
full logs remain /workspace/scratch/bbd0941aa1fa/validation/combined02.
One obsolete LOCK-PXOR refusal was replaced with explicit #UD execution cases.
The parallel-link retry failure was a test-driver dependency race; building
both numerical libraries first fixes it, as the runtime builder already does.

Conservative CPUID is unchanged. The opt-in `SKR_DIAGNOSTIC_PROBE_AMD64_V1`
profile is explicitly INCOMPLETE ISA fault finding; it requires all x87/SSE
backends and precise traps, and prints an experimental marker at startup.
See docs/P1-EXPERIMENTAL-CPU-PROBE-20261218.md. Never claim release CPU
qualification merely from the stock CPUID classifier or build-unit results.

Physical CPU snapshot ac016239 / tree4f4e9d passed five suites on Switch at
19:48:47..19:48:49 UTC (121798 x87 guest cases, SSE unmasked, x87 env,
MMX memory/LOCK, both reference and AArch64-generated execution). Original
checksummed logs are committed under Exoboot docs/evidence/p1-cpu-resume-bbd0941-01,
PR290 remote a8a5b1a062602f53cc737536019823ff12644fb4. This earlier source
pin does not cover later added instructions or any whole Linux/KDE claim.

## Active operations / resume first

- repo_state: full ARM64 native output runtime from final freeze above in new
  laptop p0/p1-runtime-probe-bbd0941-03. Existing build dependencies reused.
  The earlier 02 detached remote attempts died; preserve their files, do not
  treat an empty driver stderr as completion. Keep the remote build session
  open or use a properly detached owned supervisor.
- handoff_audit: NEW hosted stock-amd64v1-ac46e6b-01 on Yoda Linux, older coherent
  remote07c39e2 / localac46e6b. Keep its exact identity; compare any unsupported
  opcode against the newer physical freeze before fixing/repeating.
- sse_baseline: NEW physical S32 launcher in an isolated Exoboot worktree.
  D=/run/p0/p1-stock-amd64v1-s32-01, fresh128MiB bounded COW, guest1536MiB;
  reuse original immutable S31 base read-only, no duplicate650MiB copy.
  Expanded initrd38792704 bytes/fa861607... preserves original CPIO bytes.
  Startup280MiB/core24MiB/GPU256MiB/host128MiB policy; prestage reserves80MiB
  additionally for transfer. Actual new gate and package-size check required.

Sole serial11 capture device NXV-2889FE3E-2FFA0E, boot ID
6c5e1d11-b4f9-4e8d-8a87-6da2f8c8ebe6. Last issued command0054; inspect actual
queue before numbering. Most recent live MemFree2753032KiB/CmaFree515072KiB,
not reusable admission. No new guest desktop/frame or cold-boot acceptance.

Use short filtered outputs. Preserve full logs on equipment, small commits,
and exact source trees; Yoda memory checkpoint1496 has coordination context.

## Preserved x87 lane history

# x87 arithmetic lane handoff

## Recovery checkpoint — 2026-12-18

This worktree was recovered at base `70cb596` on branch
`feat/x87-arithmetic-compare-20261218`. Existing uncommitted changes to the
x64 decoder/dispatcher, optional build target, and x87 arithmetic regression
were preserved in a WIP commit before further work. Their correctness had not
been established in this continuation; this checkpoint is preservation, not
qualification. No CPU capability flag is being promoted.

Scope: guest x87 arithmetic and comparison via the existing ext80 numerical
backend. Root integration and physical Switch operations belong to the parent
agent; this lane does not publish or operate equipment.

Next: inspect inherited changes, build/run a bounded meaningful regression,
correct failures, record final results and remaining x87 contract gaps here.
Full working logs remain outside tracked source in the lane's scratch logs.

## Arithmetic/comparison checkpoint

Recovered implementation now executes register and m16/m32 integer/m32/m64
real FADD/FMUL/FSUB/FSUBR/FDIV/FDIVR; FCOM/FUCOM and their pop forms;
FSQRT; plus this continuation's FRNDINT, FTST, FCOMI/FUCOMI/FCOMIP/FUCOMIP.
The opt-in flag is `SKR_DIAGNOSTIC_X87_SOFTFLOAT`, together with
`SKR_DIAGNOSTIC_TRACK_OS_XMM` and the ext80 library. No CPUID flag changed.

Validation: `make check-x64-x87-arithmetic` runs the host guest/native
instruction oracle plus ordinary and diagnostic default-disabled profiles.
The extended host corpus passes 58,688 instruction comparisons and 44 focused
guest controls. Corpus digest (reference/ARM comparison input):
`43686b46d898218442200fd124d065e98f816b74d8e65abf67a1332d0974a36f`.
Controls cover LOCK/#UD ordering, #NM before deferred #MF, canonical DS/SS
faults, atomic split-page reads, MMIO refusal, address-size/REX/FS/RIP
addressing, instruction-fetch priority, and deferred divide-by-zero.

Native flag-comparison checks revealed behavior to preserve explicitly:
FCOMI/FUCOMI preserve C1 unless there is a stack fault; unmasked denormal
still writes CF/PF/ZF while suppressing pop. Invalid operand suppresses
CF/PF/ZF, but OF/SF/AF are cleared. The checked Intel SDM instruction page
lists unconditional C1 clearing, contrary to the measured host result;
the regression preserves raw native state comparison, not that prose rule.
Sources consulted:
- https://intel.github.io/SDM/instruction/FCOMI-FCOMIP-FUCOMI-FUCOMIP.html
- https://intel.github.io/SDM/instruction/FRNDINT.html
- https://intel.github.io/SDM/instruction/FTST.html

Logs: `/workspace/scratch/2c4a84bc3181/x87-arithmetic-logs/`.
`run-inherited.log` records original passing scope; the extended log records
the latest result. Intermediate mismatches were diagnostic development, not
accepted guest behavior. ARM/Switch execution is still owned by root.

Remaining contract gaps: transcendentals, BCD, many existing stack-state fault paths, reserved PC=01,
and repeated/conflicting prefix handling are not qualified. This is not a
complete FPU and must not enable CPUID.FPU. Root owns environment/control
operations; do not overwrite that parallel work.

## Conversion checkpoint

Added FILD signed16/32/64, FIST and FISTP signed16/32, FISTP signed64, and
rounded FST/FSTP float32/64 through the same optional backend. This replaces
the old exact-normal-only real store path only in the opt-in profile. The
normal and TRACK_OS_XMM-only profiles retain their previous behavior.
FISTTP remains outside scope (SSE3 extension).

The host check now passes 60,899 guest/native comparisons and 70 targeted
controls, including stack overflow/underflow, all four rounding directions,
masked/unmasked operand/overflow/underflow/precision exceptions, suppressed
stores and pops, split-page write rollback, #NM/#MF, and default refusal.
No numerical-library corpus was repeated. Conversion digest:
`fe6f40faea2dec0ece10ee51719ad368649c642949a2c880ba4abd932fb66bbe`.
The arithmetic digest is unchanged. For cross-target checking the binary
accepts arithmetic and conversion digests as its first and second arguments.
On AArch64 it also runs reference and native engines and compares both digests.

Latest logs: `check-conversions.log`, `build-conversions.log`,
`run-conversions.log` in the same scratch log directory. Hardware Switch
execution and mixed-lane integration still require the parent's validation.

## Register primitives checkpoint

The opt-in register dispatcher adds FXAM, FFREE, FINCSTP/FDECSTP, FNOP, and
the complete FLD1/FLDL2T/FLDL2E/FLDPI/FLDLG2/FLDLN2/FLDZ constant set.
Constants honor RC while ignoring PC and do not raise precision; masked
and unmasked stack overflow is handled. FXAM preserves sign classification
even for empty slots and classifies unsupported encodings without exceptions.
Native checking confirmed FFREE clears C1. A small 262-case addendum covers
the new forms, all RC/PC settings, stack overflow, FXAM edge classes and TOP
wraparound. `check-register.log` records 61,161 total host/native comparisons.

Arithmetic and conversion digests remain unchanged. The new register digest
is printed on the third result line and can be passed as argv3 on AArch64.
Further FLD ST/FXCH/FST ST/FCMOV and sign-operation stack behavior is next.

## Register transfers and conditional moves checkpoint

Added all eight FCMOV conditions for ST0..ST7; repaired FLD ST, FXCH,
FST/FSTP ST, FCHS/FABS masked/unmasked stack behavior in the opt-in profile.
FLD with an empty source reports underflow even when the push slot is full.
Masked FXCH replaces each empty input with indefinite and exchanges it with
the other input. FCMOV checks stack validity even when its condition is false,
and successful FCMOV preserves C1. These details were checked against native
execution, including SNaN/unsupported payload transfers without quieting.
Undefined required integer condition flags leave execution unsupported without
mutating x87 state. Header dependencies now include both optional x87 helpers,
so changing them rebuilds consumers.

`make check-x64-x87-arithmetic` passes 63,673 guest/native comparisons and 86
focused controls. Added register cases cover all encodings, representative
ST0/ST1/ST7 aliases, stack-full/empty combinations, both invalid masks,
all CF/ZF/PF inputs, and #UD/#NM/#MF priority. This added 2,512 native cases;
it did not repeat or expand the underlying numeric backend qualification.
The register digest is now
`585bcda4d79645bc2b0071c2686ea7c0d8b5f8cae589a415d7efe9ccdf2b6462`;
the arithmetic/conversion digests remain unchanged. `check-stack.log` is the
latest full check. CPUID remains unchanged; scale/remainder/transcendental
instructions and other gaps still prevent declaring complete FPU support.

## Scale/extract checkpoint

FSCALE and FXTRACT are now dispatched through the optional x87 backend.
Imported `extF80_scale.cc` and `extF80_extract.cc` byte-for-byte from the same
Bochs commit `0fa85971024ed751d9660a3c9fdc56df07e6984b`; verified both upstream
Git blob identities and added them to the SHA-256/size/URL manifest. The vendor
verifier now checks 30 ext80 files plus the unchanged shared source set. Both
retain the original BSD notice; no Bochs CPU dispatcher was imported.

Added 738 native instruction comparisons: scale truncation, huge exponents,
normal/subnormal/pseudo encodings, NaNs/infinities/zero, masked and unmasked
exceptions, full/empty FXTRACT stack, PC independence and all RC values.
The host run passes 64,411 total comparisons and 94 controls.
Arithmetic/conversion/register digests are unchanged; transform digest:
`67a978dc76b0be0842054afd5d3842d9cdc8a1d06ac5034b6d38a49248b26b56`.
The binary accepts this as optional argv4. Logs: `verify-transform-vendor.log`,
`run-transform.log`, and `check-transform.log`.

## Partial-remainder checkpoint

FPREM and FPREM1 now execute using a bounded portable integer reduction in
the existing ext80 wrapper. Each partial step divides at most 63 shifted
significand bits and reduces the dividend by at least 32 exponent bits;
C2 requests another guest instruction. Completed reductions expose Q0/Q1/Q2
through C1/C3/C0, with truncation for FPREM and nearest-even quotient for
FPREM1. Signed zero, invalid inputs, denormals, stack faults, PC/RC independence,
and masked/unmasked operand/underflow cases are included.

No additional upstream source was imported for remainder: existing pinned
classification, NaN propagation and packing helpers are reused. The division
loop uses uint64 operations with explicit carry and never uses host float,
host long double, compiler-specific int128 or an unbounded host loop.
The upstream Bochs partial-remainder implementation was consulted as a primary
reference; its old CPU compatibility dependencies were not introduced.
Architecture references:
- https://intel.github.io/SDM/instruction/FPREM.html
- https://intel.github.io/SDM/instruction/FPREM1.html
- https://github.com/bochs-emu/Bochs/blob/0fa85971024ed751d9660a3c9fdc56df07e6984b/bochs/cpu/fpu/fprem.cc

`make check-x64-x87-arithmetic` passes 64,741 guest/native comparisons and 102
controls, adding 330 remainder cases. The native oracle compares completed
loops because intermediate partial results may depend on the CPU's reduction
size. The guest path independently checks the required exponent progress at
each partial step. Explicit cases cover nearest-even ties, operand signs,
63/64-bit reduction boundaries and fractional carry; no numerical-library
qualification campaign was repeated.

The first three digests remain unchanged. Transform digest/argv4 is now:
`31777643afd03252dbeb4ad660869179ac5b57e75e77f5d7c7999258a969116a`.
Latest log is `check-remainder.log`. Remaining x87 work includes transcendental
and BCD operations, numeric PC=01 and additional-prefix behavior; FPU is still
not advertised by this lane. Parent owns integration and hardware validation.

## 2026-12-19 active continuation: S33, native05 and qualified future fixes

Root recovered the existing physical S33 without restart. Its original native04
binary/PID20200/start8209942 remain unchanged; only root owns USB/lifecycle.
The original kernel W+X check completed at guest194.317269s after a finite
ESPFIX alias walk. Exact evidence is in docs/evidence/p1-s33-checkwx-20261218.
It then began the user-page-table check. The built-in virtio_blk driver has
bound vda and reported the original3GiB disk; root mount/KDE remain unconfirmed.

Native05 is complete and sealed on the laptop, sourcec6e93609, not yet deployed.
Its source/builder and physical plan are pinned in Exoboot; do not replace its
files with later sources. The future SSE-address/optional-host-clock combination
was independently qualified on AArch64 at sourceb0079ba/tree6a3c76c3 and merged
locally through31c2293. Published equivalent95f3d577 has tree48544b43.
See docs/evidence/p1-sse-clock-combined-20261218 for exact native markers.
Public structures changed: consumers require a coherent rebuild. Default clock
behavior is unchanged; neither S33 nor native05 uses the new clock provider.
Physical/stock/performance qualification of these future fixes is still pending.

Latest detailed continuation is in Exoboot HANDOFF.md and YodaBR1548. Technical
tool cancellations are not owner stop requests. Preserve active progress and
resume autonomously; never relaunch an uncertain process without identity checks.

## S33 terminal PF and the next integrated candidate

S33 ended itself raw3 at2026-12-18T22:41:42Z after both checkwx passes and
the original kernel's Run /init announcement. Final2211316985 instructions;
no original userspace execution or KDE frame is yet proved. Exact __put_user_8
MOV atffffffff821f2f9d faulted on000071c5c4d7a068. The active-PF refusal is
shared by native04/05; do not repeat that whole boot unchanged.

The before-fix witness and minimal retirement-based continuation correction
are integrated through d593b58, with explicit persisted no-progress guard.
Exact sourcef9bd549/tree5b273ef2 passed fresh full-profile AArch64 reference and
native gates, ordinary privilege/IRQ controls; evidence is in
docs/evidence/p1-pf-continuation-20261218. This does not identify which preceding
S33 kernel path retained its PF metadata. Bounded explicit terminal diagnostics
now include pf-no-progress and remain protected against full host-RNG dumps.

Native05's isolated reciprocal control passed on the physical Switch at
22:56:04Z: API59160/guest23664/faults72, raw0, nice19. Its first launcher
attempt never ran the CPU binary because the host lacked the nice applet;
verified self-renice recovered that path with all resource caps unchanged.
Full S33 archive02 and COW are now fsynced/rehashed on the laptop,56 files,
archiveSHAaee3c6f1136a23df89db0f1b0cd5c3f9c31b32fcf423fd89f4ea3f5dab911aec.
Native06 must rebuild every consumer coherently with the paired Exoboot builder
and its mandatory PF/SSE/clock/final-diagnostic ARM gates. The cache observer is
parked and is not included. Hardware remains under root's sole ownership.
