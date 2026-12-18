# Remaining baseline SIMD moves — 2026-12-18

## MOVDQU and MOVAPD

Base: `46f5b35`; its production CPU tree is local `202587a`, corresponding
to the root-owned frozen remote build `9ace70f9`. This branch does not
change or qualify that already staged physical build.

A decode-only audit reproduced missing MOVDQU stores/register forms and
MOVAPD. They now reuse the existing scalar/packed bit-move executor. The
complete move decoder runs before the older MOVDQU load alias, so every
MOVDQU form has the same address, LOCK and control-fault behavior. No system
opcode enum values changed. An explicit operand-alignment field distinguishes
MOVAPD's 16-byte alignment requirement from unaligned MOVDQU/MOVUPD.

Both directions, all sixteen XMM registers, source/destination aliases and
REX.W-ignored forms are covered. Addressing includes SIB, RIP-relative,
address-size truncation and FS/GS bases. Packed moves transfer exactly
16 bytes; memory stores are staged before any commit. Misaligned MOVAPD
delivers #GP before operand translation. Noncanonical addresses preserve
the existing precise #GP/#SS distinction. LOCK and CR0/CR4 faults precede
memory access; bit moves do not consume pending x87 or SIMD exceptions.

Validation:

- 360 actual AMD64 value cases, including the three existing move families.
- Eight actual AMD64 fault cases: MOVAPD alignment #GP before page faults,
  aligned inaccessible operands, and MOVDQU cross-page load/store faults.
  XMM/MXCSR and accessible destination bytes remain unchanged on failure.
- 7,335 guest cases, including all-register and addressing combinations,
  fault/state preservation, page-table aliases, alignment priority, LOCK,
  noncanonical stack/data segments and instruction-fetch boundaries.
- The expanded suite passes UBSan; the default-disabled control passes.
- The existing complete SSE startup/transaction fixture passes. Twelve
  former refusal rows are now explicit positive controls. Its MOVDQU R12
  noncanonical case now requires #GP and unchanged CR2 instead of the old
  generic memory refusal.

Full local logs:
`/workspace/scratch/bbd0941aa1fa/sse-baseline-moves-validation/`.
CPUID, guest files and historical evidence are unchanged. No hardware,
remote operation or complete SSE/SSE2 qualification occurred in this lane.

The independent `repo_state` agent reviewed the frozen MOVDQU/MOVAPD
production delta read-only and found no blocker; it did not repeat tests.

## SHUFPS memory

The next isolated change admits `0F C6 /r imm8` through the existing
permutation decoder. Memory sources share its 16-byte alignment, staged
read, FS/GS/address-size handling and precise control/fault path. The full
instruction length includes the immediate when forming RIP-relative
addresses. The first two output dwords select from the old destination;
the last two select from the source snapshot. XMM publication follows all
selection, including when both register operands alias.

Plain register SHUFPS keeps its existing dispatcher. The shared path also
handles REX.W-ignored and prefix forms that the old dispatcher refused.
Existing system opcode IDs are unchanged; one permutation operation was
appended. SHUFPD and VEX/EVEX boundaries are unchanged.

The new fixture executes all 256 selectors across four register placements,
memory/register operands and both REX.W settings: 4,096 actual AMD64 cases.
It also runs 4,115 new guest cases. The extended existing permutation suite
adds addressing/LOCK controls for SHUFPS, totaling 841 cases while retaining
its original value-corpus fingerprint `b34ccd78bf6540b5`. Together the native
matrix contains 4,864 cases. The default-disabled control and full existing
SSE startup fixture pass. UBSan validation is recorded in the local logs.

Fault controls require unchanged XMM/MXCSR/x87/GPR state and no retirement:
misalignment before translation, missing/supervisor/MMIO/backing failures,
noncanonical DS/SS/GS, CR0/CR4 priority, LOCK, and a missing/NX trailing
immediate page. Exact page-end reads and 15/16-byte decoder boundaries are
also checked. Seven former refusal rows became positive controls.

`repo_state` independently reviewed the frozen SHUFPS production delta and
found no blocker, without repeating the suite. No physical execution of
either new commit is claimed.

## MOVNTDQ

The final isolated follow-up adds `66 0F E7 /r` as an aligned 16-byte memory
store, reusing the checked move decoder and transactional write path. REX.W
is ignored. A reserved register encoding uses the existing no-operand #UD
dispatcher before CR0/CR4 checks; LOCK also remains #UD. No enum ID changed.

The cache policy is a hint: the serialized RAM backend completes the same
ordinary store and retains the existing conservative SFENCE/MFENCE host
barriers. This does not claim non-temporal host-cache performance or SMP
qualification. The actual native test emits SFENCE before inspecting its
streaming writes.

Final combined move validation passes 378 actual AMD64 value cases and 12
native fault cases, 7,595 guest cases, the default-disabled control and the
complete older SSE startup/transaction fixture. The native fault additions
check MOVNTDQ's #GP before translation, aligned-page #PF and reserved-register
#UD with unchanged XMM/MXCSR and destination bytes. Guest cases additionally
cover all XMM source registers, address forms, control/LOCK priority, implicit
SS versus FS and reserved-register #UD with disabled floating-point state.
The final suite's UBSan logs are in the same validation directory. The one
old MOVNTDQ memory refusal is now a positive decode control.

`repo_state` reviewed the frozen production delta read-only and found no
blocker. No hardware run, current S32 artifact, CPUID bit or guest file was
changed by this work. Await the actual physical boot evidence before
selecting another CPU gap.
