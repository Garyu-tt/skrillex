# Shared SSE floating/conversion canonical faults

Isolated base: `6989c52e38caec04a684e33941000c2375196e83`.
This fixes the concrete common memory-path gap discovered during the RCP/RSQRT
qualification. Native05 remains frozen to `c6e9360`; this is a future candidate.
No numerical operation, CPUID advertisement, guest image, active runtime or
physical hardware state is changed.

## Contract and bounded change

Intel SDM Vol1 section3.3.7.1 (Canonical Addressing) specifies #SS for explicit
RSP/RBP stack references, #GP for other base registers and FS/GS overrides, and
ignored CS/DS/ES/SS overrides in64-bit mode. R12/R13 do not inherit RSP/RBP's
segment just because they share encoding fields. Primary source:
https://cdrdv2-public.intel.com/843820/325462-sdm-vol-1-2abcd-3abcd-4-1.pdf

The current `x87_memory_segment` already expresses this contract, and
`skr_x64_interrupt_enter_x87_fault` already supports #SS/#GP with error code0.
No decoder redesign is necessary. The only production changes are the
SSE_CONVERT and SSE_FLOAT memory checks in `execute_system`:

1. Retain the existing refusal for an operand whose linear byte span wraps
   UINT64_MAX; this patch does not qualify wrapped memory accesses.
2. For non-wrapping16-byte operands, check mandatory alignment first (#GP).
3. Check the complete canonical span and deliver #SS or #GP using the existing
   segment-aware helper before operand translation, A/D staging or SoftFloat.

Actual AMD64 testing caught a significant ordering detail: a misaligned packed
ADDPS operand based on noncanonical RSP raises #GP, not #SS. The initial test
assumption failed and is retained in `baseline.log`; the corrected oracle then
confirmed alignment precedence across the included packed arithmetic and
conversion forms. A blanket copy of canonical-before-alignment ordering would
have been incorrect here. Existing LOCK/CR0/CR4 and masked-profile refusal
priorities are unchanged.

## Focused fixture

`tests/x64_sse_address_fault_regression.c` covers ADDPS/ADDSS/UCOMISD/RCPSS,
CVTSI2SS/CVTSI2SD, CVTTSS2SI/CVTTSD2SI and CVTPS2PD/CVTPD2PS. The real AMD64
oracle executes generated instruction bytes with RDX/RSP/RBP/R12/R13 and all
six segment prefixes plus no prefix, with aligned/misaligned noncanonical
addresses. It captures the actual trap number/error code and unchanged
MXCSR/XMM0/RAX through an alternate signal stack. FS/GS bases are read, not
modified. Its address is noncanonical under both48-bit and57-bit paging.

Guest tests cover CPL0/CPL3 refusal without a usable IDT (zero retirement and
byte-for-byte fixture preservation after warming instruction-fetch A bits),
real error-code0 handler frames, RIP skip/IRET recovery, and a subsequent
ordinary instruction. Handler stack/descriptor writes are architectural;
operand RAM, operand A/D bits, XMM/x87/MXCSR and CR2 remain unchanged. Extra
controls cover LOCK, EM/TS/OSFXSR priority, both canonical boundaries, wrapped
span refusal and successful address32 zero-extension.

Both enabled and masked optimized profiles currently pass:

```text
SSE address actual AMD64: 700 canonical-priority/segment controls PASS
SSE address faults: native=700 atomic=1400 recovery=60 priority=80 PASS
```

The ordinary default decoder still refuses all tested optional floating forms.
The RCP regression's former noncanonical refusal assertion is updated to
require delivered #GP; its earlier sealed results remain historical and are
not rewritten. `make BUILD_DIR=<dir> check-x64-sse-address` is the focused gate.
An AArch64 static `aarch64/x64-sse-address` target is also provided but not yet
executed for this candidate.

Independent read-only production review by `/root/repo_state` found no blocker.
Full local logs are retained under
`/workspace/scratch/bbd0941aa1fa/sse-address-validation/`.
Fresh core/SoftFloat objects built with `-O1 -g -fsanitize=undefined
-fno-sanitize-recover=all` passed the same address fixture. Both optimized
profiles, the default control and UBSan exited0. `check-x64-sse-approx` passed
both enabled profiles and its two default refusal controls with the corrected
#GP assertion. The unchanged scalar-conversion gate passed17,920 native/guest
cases (historical corpus digest
`4d65b6ad46f850dcbbc14db2b78e380a1fc5c23aa83f2fa83544f8c95ea3be60`)
plus168 extended-register/RSP/alias/precise-fault controls. Vendor integrity
checks also passed; numerical code and old corpus receipts were not changed.

The complete logs are `check-v1.log`, `ubsan-build.log`, `ubsan.log` and
`regressions.log`; bounded result lines are copied into `results.txt`. The
earlier compiler warning and native priority assertion remain in their original
baseline logs rather than being replaced with successful output.

## Limits

No physical Switch or guest execution, runtime05/S33 alteration, whole-runtime
rebuild or broad ISA expansion is included. The shared64-bit wrapped-span
refusal remains explicit. Other move/integer memory helpers are not changed or
qualified by this patch; any analogous alignment-priority question there is a
separate follow-up, not grounds to widen this change.
