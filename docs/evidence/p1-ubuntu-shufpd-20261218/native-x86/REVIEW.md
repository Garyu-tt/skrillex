# Independent SHUFPD source and native-instruction review

No blocking finding in the reviewed four-file SHUFPD change. Exact base and
source SHA256 values are recorded in `review.json`; no author file was edited.

## Source checks

- Mandatory 66 chooses legacy SHUFPD, while the existing SHUFPS acceptance
  boundary remains unchanged. REX.R/B extend destination/source; SHUFPD REX.W
  and register-form REX.X do not change lane semantics.
- Register execution reads both old operands into temporary bytes before the
  destination commit, including self-source. Only immediate bits 0 and 1 choose
  the two qwords. No host floating-point operation touches NaNs or MXCSR.
- Memory addressing includes the immediate byte in RIP-relative next-PC
  computation and preserves the existing SIB and signed-displacement decoder.
- The memory form stages a full 16-byte read and commits XMM only after successful
  access validation. Its alignment and SIMD-control faults occur before operand
  translation/MMIO through the existing common gate.
- The new opcodes are inside the existing gated SIMD range and CPL3 allow-list.
  Default/non-diagnostic decoding remains unavailable as before.
- The author's tests cover every register pair and lane choice, all 256 immediate
  values, self-source, ignored REX bits, memory SIB and forward/backward RIP forms,
  permissions/backing failures, alignment/control priority and truncated fetch.

The known fail-closed boundary for noncanonical operands remains explicit; this
patch does not claim full SSE2, VEX/EVEX, segmented or address-size-override support.

## Independent hardware oracle

Compiled and executed actual legacy SHUFPD instruction bytes on the exposed
x86_64 AMD EPYC host, independently of Skrillex:

- 256 immediate values times six forms: distinct-register, self-source and m128,
  each with and without ignored REX.W: **1,536 lane/payload controls PASS**.
- Negative-zero and signaling-NaN payloads are copied exactly and MXCSR remains
  unchanged in every successful case.
- Four aligned m128 controls return normally. Sixty unaligned m128 controls
  terminate a dedicated child with SIGSEGV, confirming that legacy alignment
  checking must remain in this implementation.

`oracle.stdout`, `oracle.stderr`, `oracle-exit.txt`, the full native oracle source
and build receipt preserve the execution. The initial generated oracle C had an
extra closing brace and failed compilation; `native_shufpd_oracle.first-invalid.c`
retains that harness error. It was corrected before the successful build, without
changing any Skrillex source or guest artifact.

The author's completed regression receipts in
`build/ubuntu-fault-evidence/memory.json` were inspected and show both diagnostic
and default-profile suites exiting zero. This review did not redundantly rebuild
those same suites. Native x86 instruction agreement and source review do not
establish a completed Ubuntu or KDE boot on Switch; ARM64/full guest continuation
has its own execution evidence.
