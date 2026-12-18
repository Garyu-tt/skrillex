# SIMD LOCK expectation update

The newly supported 66 PXOR form now produces the SSE integer #UD path;
it is no longer an undecoded instruction. Its old negative assertion was
replaced with execution checks for register and memory forms. MOVSS/MOVSD/
MOVUPD LOCK controls are explicit too. All 40 added cases preserve x87/XMM
state and CR2, fault before EM/TS/OSFXSR or absent operand access, and record
the original RIP in the exception frame. Other negative cases remain,
including unsupported MOVDQU and repeated MMX LOCK prefixes.

Host result on source b6c7f2c plus this test-only change: 836 native AMD64,
5,961 guest reference cases and default-disabled controls pass. Full logs:
/workspace/scratch/bbd0941aa1fa/sse2-permute-logs/test-lock-update.log.
