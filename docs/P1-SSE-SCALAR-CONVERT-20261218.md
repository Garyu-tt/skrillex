# Scalar SSE/SSE2 conversions

This adds 14 legacy scalar forms to the existing SoftFloat guest profile.
The CPUID policy and guest images are unchanged.

| Instructions | Source | Destination behavior |
| --- | --- | --- |
| CVTSI2SS, CVTSI2SD | Signed GPR/RAM 32 or 64 bits, selected by REX.W | Replace low 32/64 XMM bits, preserve the remaining XMM bits |
| CVTSS2SI, CVTSD2SI | Low XMM/RAM 32 or 64 bits | Round using MXCSR.RC into GPR32/64; GPR32 writes zero the high half |
| CVTTSS2SI, CVTTSD2SI | Low XMM/RAM 32 or 64 bits | Truncate toward zero into GPR32/64, independently of MXCSR.RC |
| CVTSS2SD, CVTSD2SS | Low XMM/RAM 32 or 64 bits | Convert float width and preserve the other destination lanes; REX.W is ignored |

The adapter passes actual masks/rounding/DAZ/FTZ into the pinned integer
SoftFloat functions. It returns raw bits and newly raised exceptions; the guest
dispatcher commits neither GPR nor XMM output before exception processing.
The unmasked profile delivers #XM, or #UD if CR4.OSXMMEXCPT is clear, with the
original RIP and unchanged destination. Older masked-only behavior is retained
without the unmasked option. Invalid masked integer conversions produce the
architectural indefinite value. Ordinary conversion into RSP updates the
runtime's saved stack pointer as well as the register image.

RAM operands read exactly four or eight bytes without a packed-vector alignment
restriction. Page faults and control/LOCK errors precede arithmetic. Cross-page
failure preserves destination and staged operand A/D state. These conversions
do not deliver a pending x87 exception. Other previously documented noncanonical
address, #AC and prefix qualification limits remain.

Instruction definitions follow [Intel SDM Volume 2A](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf),
the CVTSS2SI/CVTTSS2SI/CVTSI2SS/CVTSS2SD/CVTSD2SS entries and corresponding
double-precision forms. The existing actual-mask exception path follows Volume
1 section 11.5.3.

## Shared numerical implementation

Eleven byte-preserved conversion/primitives files extend the previous four SSE
comparison files. Four rounding/common-NaN helpers already present in the ext80
source inventory are reused and compiled once in the common object list.
The ext80-specific list excludes those same objects. The existing 42-file and
28-file vendor manifests remain untouched; the SSE extension is now 15 files
at the same upstream pin. `tools/verify_sse_softfloat_vendor.py` verifies all
three inventories. Builds perform no network access.

## Checks

```sh
make -j2 check-x64-sse-convert
make -j2 check-x64-sse-convert-aarch64
```

The 17,920 native AMD64/guest comparisons cover all 14 forms, all rounding modes,
masked/unmasked results, DAZ/FTZ combinations, existing sticky flags, positive
and negative integer boundaries, half values, infinities, both NaN classes,
denormals, finite overflow and exact/inexact tiny float-width results. Every
memory case ends exactly at a protected page boundary. An additional 168 guest
controls check high registers, register aliases, GPR32 zero extension, RSP
destinations, pending x87 state and page/control/LOCK priority.

The frozen corpus is
`4d65b6ad46f850dcbbc14db2b78e380a1fc5c23aa83f2fa83544f8c95ea3be60`.
The new tests pass on AMD EPYC 9V74 with GCC 14.2.0; final UBSan results and the
shared ext80 link check are recorded in the lane handoff. Native ARM64 CI uses
the same corpus and both guest execution modes where available. This lane has
not executed these changes on Switch, booted KDE or promoted an ISA feature.

Full development and validation logs stay under
`/workspace/scratch/bbd0941aa1fa/sse-unmasked-validation/convert-*`.
Packed float/integer conversions and MMX conversion forms remain separate
follow-up work; this change claims only the scalar forms listed above.
