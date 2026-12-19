# Queued SIMD unmasked exception research

Historical checkpoint. The resumed implementation and current validation are
described in [P1-SSE-UNMASKED-20261218.md](P1-SSE-UNMASKED-20261218.md).

Status: research only; no arithmetic or guest state changes. The implementation
queue moved to the x87 ext80 foundation after the stock kernel's honest CPU
profile exposed its missing-FPU gate. This worktree remains based on
93cc5714aad5ab9a8caa88bef8c472827fef0d55.

The existing masked backend deliberately sets every SoftFloat mask and refuses
unmasked MXCSR. An extension must pass the actual mask bits: the pinned Bochs
roundPackToF32/F64 implementations have mask-dependent underflow and overflow
paths, including inexact flags and scaled results. Changing only exception
reporting after an all-masked computation would be incorrect.

The native oracle must observe precise #XM context, destination preservation,
MXCSR flag changes, pre-computation versus post-computation priority, mixed
packed lanes, DAZ/FTZ, exact tiny results, and pre-existing sticky flags. Existing
sticky flags alone do not raise a new SIMD exception. Memory/CR0/CR4 fault
priority and CR4.OSXMMEXCPT's #UD fallback need a separate guest contract.

Primary references consulted:

- Intel SDM volume 1, sections 10.2.3 and 11.5.3:
  https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf
- Current combined Intel SDM revision 090:
  https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf
- Intel's preview helpers (the PDF remains authoritative):
  https://intel.github.io/SDM/definition/FP_Prioritize_Operand_Exceptions.html
  https://intel.github.io/SDM/definition/FP_Prioritize_Exceptions.html
  https://intel.github.io/SDM/definition/FP_Check_Exceptions.html

The preview's aggregate exception rule suppresses new post-computation flags
when any unmasked pre-computation exception is present. The per-operand rule
must also be checked. These are research constraints, not completed oracle
results or a completed unmasked implementation. No CPUID promotion is implied.
