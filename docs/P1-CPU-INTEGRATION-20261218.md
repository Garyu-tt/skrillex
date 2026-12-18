# CPU component integration after the physical S31 panic

## Result and scope

The first integration freeze combines qualified CMPXCHG8B, MMX state-transfer and
FX/MXCSR control changes with the original-loader PMINUB implementation.
The production freeze is `45e46bd69d12dafd7dc7b9115c1d99784091ab31`, tree
`a2ea67534a990e1bff5e39f238607bbbe426ef1e`. The following related-test correction
changes no production instruction, CPU feature bit or guest file.

The original glibc classifier still reports ISA level zero and rejects the
libc requirement of baseline level one. Actual leaf-1 EDX is `0000a170` in the
default build and `0000a171` in the historical partial-x87 diagnostic profile.
Only the independently qualified CX8 bit was newly admitted. MMX, FXSR, SSE
and SSE2 remain unadvertised. The historical partial-FPU override is not proof
of a complete x87 contract and must not be used as full-baseline acceptance.

## Integration decisions

| Component | Original reviewed commit | Integrated commit | Boundary |
| --- | --- | --- | --- |
| MMX transfers and FNSAVE tag reconstruction | `d788e24` | `69ce398` | Diagnostic transfer subset; MMX feature remains absent. |
| CMPXCHG8B and CX8 | `bc4f213` | `df2af62` | Serialized single-vCPU long-mode System execution; no CX16 or guest-SMP claim. |
| CMPXCHG8B qualification and CI | `23a6f72` | `48bb943` | Exact component source and result seals retained. |
| Legacy FXRSTOR and MXCSR load/store | `bb3ab26` | `45e46bd` | Diagnostic controls; no FXSR/SSE promotion. |

Existing opcode numbers were preserved. MMX and FX values were appended after
PMINUB, and control checks explicitly classify their families. In particular,
the old contiguous XMM range was not extended through the adjacent MMX
opcodes. Makefile conflicts retained every contributing test target.

## Checks and the related-test correction

The first integration run passed nine programs covering PMINUB, MMX transfers,
the unchanged stock ISA classifier, CMPXCHG8B, CPUID and paged execution.
After FX integration, ten of the eleven selected programs passed. The older
SSE suite still classified newly supported MMX transfer and PMINUB memory
bytes as unsupported. Its failing outputs are retained.

Five old unprefixed transfer witnesses were moved to positive MMX controls.
They execute with OSFXSR disabled, check the shared x87/MMX bank and verify
that XMM, MXCSR, GPRs, flags and unrelated memory are preserved. The old
`66 0f da 00` witness now checks unsigned PMINUB memory execution with
signedness-sensitive data. Unsupported encodings retain their refusal
checks, which now report the exact failing bytes. The entire SSE suite then
passes, including its original physical/alpine/Ubuntu code witnesses,
control checks and memory-transaction tests.

Raw builds, all intermediate failures, the passing follow-up and hashes are
preserved in [the integration evidence](evidence/p1-cpu-integration-20261218/).
The production source is unchanged by the test correction. Independent
component AMD64 oracles and AArch64 qualification remain in the individual
MMX, CX8 and FX packets; those are not retroactively called a whole integrated
physical run. A dedicated workflow now builds and executes the combined
families on native AMD64 and ARM64, including positive native-execution
markers on ARM64. Its definition alone does not establish a completed CI run.

The subsequently observed native CI is complete for exact published head
`69dad8547836802ea16e55e6a8045a9f867221d1` (local `0d04fe6`, exact tree
`fd962c8df55d96fb0e8c19f2b8a4a079c260b5f7`):

- [Combined baseline components, run 50354181211](https://github.com/Garyu-tt/skrillex/actions/runs/50354181211): native AMD64 and ARM64 both passed.
- [CMPXCHG8B contract, run 50354181433](https://github.com/Garyu-tt/skrillex/actions/runs/50354181433): native AMD64 and ARM64 both passed.

## Qualified extensions

SoftFloat foundation PR #1710 is integrated as `467b897` and `c99ddb9`;
published head `8b7a72ed7a67e98b113830b01aebd29079622d76` has exact tree
`eab14f0a0d49bc3c40a1e64966a20a27c839e004`. The 42 original vendored files,
101 evidence seals and 207,360-case native AMD64 oracle were rechecked after
integration. This foundation is not yet a default guest arithmetic backend.

The next integration adds MMX packed arithmetic/logic `ec20fe3` as `a094abb`
and the full-SSE fixture correction `783fc9f` as `924a923`. The original MMX
arithmetic oracle covers 89,120 hardware vector cases; 19,944 guest controls
check execution and state. Root integration reran that oracle, the default-off
control and the complete SSE suite successfully. The MMX feature remains
unadvertised. Dedicated component evidence also preserves independent review,
sanitizer checks and AArch64 reference/native execution.

For new stock-OS experiments, the partial-x87 advertisement is explicitly
omitted. A frozen `0d04fe6` runtime and original-loader classifier read back
leaf-1 EDX `0000a170`; the glibc baseline gate correctly rejects it. A hosted
control with that honest feature mask is a separate experiment, not evidence
that the full AMD64 contract is complete.

The normal Makefile hosted/native profile and the Exoboot native build script
now also omit the partial-FPU override. This prevents a later ordinary build
from silently restoring the historical experiment mask. The existing actual
guest CPUID/serial probe reads all 32 EDX bits and requires CX8 while rejecting
unqualified FPU/MMX/FXSR/SSE/SSE2 advertisements. Its real replay and PIT/IRQ
controls pass; an explicitly built historical `0000a171` profile is correctly
rejected by that probe. Both native build variants pass the compiler-boundary
tool selection test. Independent source review found no blocker. Exact local
evidence is in [the profile packet](evidence/p1-honest-cpu-profile-20261218/).
Frozen earlier binaries and recorded experiments are unchanged.

## Masked SSE/SSE2 guest arithmetic integration

The separately reviewed [PR #1712](https://github.com/Garyu-tt/skrillex/pull/1712)
adds ADD, SUB, MUL, DIV and SQRT for PS/PD/SS/SD, each with register and memory
operands. Root integrates original commits `3a78c2`, `1de175c` and `32c4be4` as
`3ed88d9`, `2623e3c` and `7eb100b`. The new SSE enum values are appended after
the existing MMX ALU values, preserving all previously integrated numbers.

Execution requires the separate `SKR_DIAGNOSTIC_SSE_SOFTFLOAT` opt-in and
qualified masked MXCSR state. Unmasked exceptions remain deliberately
unqualified. All lanes and memory effects are staged before architectural
commit; existing profiles remain unchanged by the arithmetic feature.
Root verified all 146 component seals, reran 32,513 guest controls and the
native AMD64 operand-boundary oracle, checked both disabled profiles, and
executed the entire older SSE suite plus 19,944 MMX ALU controls with the new
SSE backend enabled. All passed. Exact root outputs are in extension-02 of
the integration evidence. The dedicated workflow now also runs on the root
continuation branch. No CPUID promotion or whole-guest acceptance follows
from these component results.

## Next boundary

The exact published combined masked-SSE head `c5ba2ad647c64edfbe8114bfe70572a6c08108bb`
(local `93cc571`, tree `728d675d38dec3e033e3a4e91b2646501df39b26`)
subsequently passed native AMD64 and ARM64 jobs in all three dedicated workflows:
[masked SSE 50359122902](https://github.com/Garyu-tt/skrillex/actions/runs/50359122902),
[combined CPU 50359122885](https://github.com/Garyu-tt/skrillex/actions/runs/50359122885),
and [CX8 50359122904](https://github.com/Garyu-tt/skrillex/actions/runs/50359122904).

The next integrated MMX group, original `8d3b2d7`/`7c0a288` as
`1458af2`/`d23e3cb`, adds six compare, three pack and six unpack operations.
The independently qualified corpus has 450,816 native AMD64 vectors and
16,890 guest controls. Its 135 native footprint probes establish that low
unpacks read m32, while the other forms read m64. Separate ARM reference and
native checks and an independent 3,145,728-case dword oracle are preserved
in the component packet. Root reran the new corpus and the entire older SSE
suite with the new SSE arithmetic backend enabled; both passed. Exact root
outputs are in extension-03. No CPU bit or production enum value changed.

The completed [honest-CPU hosted control](evidence/p1-stock-honest-cpu-20261218/README.md)
now supplies a narrower next dependency: the unchanged kernel refuses missing
FPU support before `/init`. It was externally stopped after that terminal
refusal; it is not a successful full-OS boot. Portable ext80 and x87 memory,
state, conversion and exception semantics are active development lanes.

Complete the remaining MMX arithmetic, x87, SSE/SSE2 arithmetic, prefix,
fault and context-state contracts before any full baseline advertisement.
SoftFloat foundation PR #1710 supplies an independently qualified arithmetic
component; guest decoder/executor integration is separate work. Neither
these component passes nor host arithmetic concurrency proves guest SMP,
KDE, guest rendering or hardware acceleration.


## x87 memory and ext80 numerical integration

The common source freeze `70cb5965c95a6f33d4edbbf56d109192071c1206` (tree `8cd68076bf17fe7a88c078f08379fe80d17ad92e`) combines the separately qualified x87 memory-value handler and portable ext80 numerical library. The memory handler was transplanted with the existing MMX headers and Makefile targets retained. The numerical library integrated without a production conflict. Its API remains independent of guest instruction mutation.

[Extension 05](evidence/p1-cpu-integration-20261218/extension-05/manifest.json) seals 23 successful root integration commands, their raw output, all current source hashes, and the proposed combined CI workflow. Native AMD64 passed 8,960 value comparisons, 1,049 guest transaction/control cases, 188 native fault-profile cases, and the ext80 995,712-case numerical corpus. Prior MMX transfer/ALU/compare, FX, CX8, CPUID, stock ISA gate and full SSE regressions also passed. A separate build with the masked-SSE backend enabled passed both the x87 memory corpus and the existing full SSE fixture. The original component packets retain their AArch64 and independent-review evidence; these root commands themselves ran on AMD64.

The initial attempt to invoke the ext80 evidence verifier used a nonexistent path and returned exit 2. That command and its stderr are retained; the corrected `tools/verify_x87_softfloat_evidence.py` passed under optimized Python. The 323-artifact memory packet and 201-artifact numerical packet remain unchanged. The memory fault oracle keeps measured AMD and Intel profiles separate, including Intel's observed empty-stack and partial-store cases.

CI now adds x87 memory/default tests on both native runner architectures, checks the sealed historical packet, requires the generated AArch64 result, and runs the actual x86 fault-profile oracle only on AMD64. The ext80 numerical library has its own native AMD64/ARM UBSan workflow. No FPU feature bit was promoted: guest arithmetic, exception prioritization and the remaining x87 instruction families are still under development. The stock kernel's honest-profile FPU refusal remains the observed boot gate.


## MMX shifts and multiplication integration

The next source freeze `2e8ac8a71db65d11322f678c3b2d0e849c480e74` (tree `fc41b175393253d3d6d74dc5c0ee7634b679e27d`) adds the qualified `9a09d1d` implementation and `1feba46` evidence as `782036e` and `2e8ac8a`. The two CI lists and the independent ext80/shift Makefile blocks were combined. No numerical or guest execution conflict required an implementation change.

[Extension 06](evidence/p1-cpu-integration-20261218/extension-06/manifest.json) records 21 successful root commands. Both diagnostic macro configurations passed 1,912,320 native AMD64 numerical cases, 49,042 guest controls, the 308 memory-footprint probes and 128 immediate REX controls. The default-disabled target, original full SSE fixture, x87 memory corpus, MMX ALU and compare/pack/unpack suites also passed. The original component's 155-artifact packet still contains independent review, AMD and Intel comparisons, AArch64 reference/generated-native execution, sanitizer results and unchanged default objects.

An independent enum measurement compiled both the pre-integration header and the current header under default, diagnostic and combined masked-SSE profiles. All existing 60, 141 and 144 values respectively remain equal; the immediate-shift opcode is appended only in diagnostic profiles. CI requires the new native AArch64 markers for both profiles. These are arithmetic and component-integration results: CPUID.MMX remains clear until address-size, segmentation, alignment and invalid-prefix behavior are qualified. The separately developing LOCK correction is not part of this source freeze.
