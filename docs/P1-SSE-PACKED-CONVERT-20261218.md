# Legacy SSE packed conversions — 2026-12-18

The optional SSE SoftFloat profile now executes the eight packed numeric
conversions below. The unmasked profile retains precise #XM/#UD delivery.
This change reuses the scalar conversion implementation and its pinned sources;
it adds no numerical vendor files and does not change CPUID or guest images.

| Instructions | Source bytes | Destination |
|---|---:|---|
| CVTDQ2PS, CVTPS2DQ, CVTTPS2DQ | 16 | Four 32-bit XMM components |
| CVTDQ2PD, CVTPS2PD | 8 | Two 64-bit XMM components |
| CVTPD2DQ, CVTTPD2DQ, CVTPD2PS | 16 | Two 32-bit components, high 64 bits cleared |

The source is snapshotted before processing. All components use the same MXCSR
and all new exception flags are collected before the destination is committed.
An unmasked exception preserves the entire destination, including the high
half that a successful narrowing conversion clears. REX.W is ignored for
these packed forms, while REX.R/B extend XMM indices. The 16-byte RAM operands
use the existing packed alignment check; 8-byte operands permit unaligned
access when normal alignment checking is disabled. Reserved mixed prefixes,
general noncanonical-address and #AC qualification remain broader runtime
limits; this change does not claim to close them.

Encoding, component widths, zeroing and exception classes follow the Intel
[instruction reference](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf),
the CVT instruction entries and exception tables 2-19/2-20/2-22. Native AMD64
observations independently check numerical results and exception side effects.

## Validation

`tests/x64_sse_packed_convert_regression.c` executes all eight instructions on
the native AMD EPYC 9V74 and through the guest system executor. It checks
10,240 cases: mixed normal/NaN/infinite/denormal/integer-boundary components,
all rounding modes, masked and unmasked controls, DAZ/FTZ, pre-existing sticky
flags, selected individual masks and both XMM/RAM forms. Widening register
sources have a poisoned unused high half. Each RAM operand ends exactly at an
unmapped next page. A further 104 controls cover extended registers, aliases,
ignored REX.W, pending x87 state, m64 unaligned access, m128 alignment, page
faults and LOCK/CR0 priority.

Frozen result digest:

```
acbfc55214cdc643e078af96a48dc962e8d09a4476d967f847da0905cd105364
```

The native and UBSan runs pass. The prior 17,920 scalar cases and 168 controls
still match their existing digest after the shared executor was generalized,
including under UBSan. A read-only independent review by
the parallel packed-integer worker found no blocker in marker encoding,
component counts, source spans, alias handling or exception staging; that
review did not repeat the numerical suite. Full logs remain in
`/workspace/scratch/bbd0941aa1fa/sse-unmasked-validation/packed-*`.

Build targets are `check-x64-sse-packed-convert` and
`check-x64-sse-packed-convert-aarch64`; native AMD64/ARM CI runs the same sealed
corpus. The physical Switch and actual stock-guest probe remain integration
work owned by the root task. Component validation is not a KDE launch result.
