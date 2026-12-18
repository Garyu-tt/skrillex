# Independent MMX shift/multiply review — PASS

Reviewer: `softfloat_recovery`. Candidate `9a09d1d8d16ff7a30b3bb8964fd94b97899795e4`,
tree `6d539c7d277bd08b5bfc92aa49cf863be9d7441e`, parent `d23e3cb74a629ce729bf29cd77a2f1601e5f2e44`.
The reviewer made no source edits. All 20 frozen input hashes matched before
and after the review.

The production helper checks the complete unsigned 64-bit shift count before
narrowing it. Zero, boundary and oversized counts avoid undefined shifts;
arithmetic right shifts explicitly fill the sign bits. Signed word products
and PMADDWD pair sums are computed in int64_t. Truncation then preserves the
defined packed result, including the 0x80000000 overflow case.

The decoder maps register-only immediate groups /2, /4 and /6 to the same
qualified helper operations, excludes PSRAQ, and uses the physical MMX bank
without extending it through REX.R/B. It does not widen the legacy XMM enum
range. The new opcode is appended after the conditional SSE additions and
is explicitly classified in the existing MMX execution and control-fault
paths. Variable operands retain the full m64 read, including zero counts.
The executor consumes the immediate before the existing result/tag/TOP
commit, preserving the common fault and retirement policy.

A fresh GCC 14.2.0 `-O3 -fstrict-aliasing` build with assertions and existing
`-Werror` checks passed the diagnostic, default-disabled and combined SSE
macro targets. Each diagnostic target reproduced 1,912,320 hardware value
comparisons, including 557,056 immediate cases, the pinned
`e87570f9a20413dc83383692d58e9d04bcef1dc9f3ec8e71be2a1b49f6d60b11` digest,
308 native m64 boundary probes, 128 native immediate REX probes and 49,042
guest reference checks. The default target refused the added instruction
forms and kept CPUID.MMX clear. These are host reference checks; this packet
does not claim AArch64 native guest execution or physical-device results.

Optimized disassembly covers all 2,048 immediate, 11 variable and 128 REX
native paths. Saved FX state occupies `[rsp+0x20,rsp+0x220)` and the measured
image `[rsp+0x220,rsp+0x420)`. Inputs at rsp+0/rsp+8 and result at rsp+0x18
are separate; REX cases use input rsp+0x18 and result rsp+0x10. The early
clobber constraints on saved state and the flags scratch are retained.
Inputs are consumed before result writes, and the final restore reads the
saved image. `asm-audit.json` and the complete function disassemblies bind
the observations to this optimized build.

No blocking findings. Address-size override, LOCK, repeat/segment forms
outside the declared subset and SSE2 lookalikes remain refused according to
the explicit partial-ISA contract. No FPU/MMX/FXSR/SSE CPUID promotion is
part of this change. Numeric execution, instruction decode and fault policy
remain separate scopes in the qualification claims.
