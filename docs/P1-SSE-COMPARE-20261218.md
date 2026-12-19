# Legacy SSE comparisons and MIN/MAX

The existing SoftFloat guest profile now decodes MINPS/PD/SS/SD,
MAXPS/PD/SS/SD, CMPPS/PD/SS/SD (all eight legacy predicates), and
COMISS/UCOMISS/COMISD/UCOMISD. The optional unmasked profile delivers their
precise #XM/#UD exceptions through the already qualified arithmetic path.
CPUID remains unchanged.

Numerical ordering uses four byte-preserved comparison/classification files
from the existing Bochs pin; see `third_party/bochs-softfloat3e/README-sse.md`.
The original 42-file inventory is unchanged, and the extension has its own
offline verifier and source manifest.

MIN/MAX preserve the second operand on ties, including the sign of zero, and
return its original payload on unordered comparisons. Both NaN classes raise
invalid for these instructions. Comparisons distinguish signaling and quiet
predicates and respect DAZ. COMI/UCOMI produce CF/PF/ZF and clear OF/SF/AF only
after a successful operation; faults preserve the preceding flags and all XMM
registers. Scalar forms preserve upper destination lanes; COMI never writes
an XMM destination. Packed memory operands retain the existing alignment rule.

The low three CMP immediate bits select the legacy predicate. RIP-relative
addresses include that trailing byte, and a missing immediate is an incomplete
instruction. The complete LOCK form raises #UD before a task or memory fault.

Primary instruction descriptions:

- [Intel CMPPS](https://intel.github.io/SDM/instruction/CMPPS.html)
- [Intel MINPS](https://intel.github.io/SDM/instruction/MINPS.html)
- [Intel COMISS](https://intel.github.io/SDM/instruction/COMISS.html)
- [Intel SDM Volume 1, SIMD exception rules](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf)

## Validation

`make check-x64-sse-compare` compares 5,632 cases with native AMD64 instructions,
including real #XM signal frames. NaN payloads, signed zero, finite ordering,
infinities, denormals/DAZ, masked/unmasked outcomes, register/RAM forms, and
flags are compared. The guest uses high CMP immediate bits to check that they
are ignored. Additional controls cover a RIP-relative memory operand, missing
immediate, valid 15-byte and invalid 16-byte encodings, and LOCK/TS/page-fault
priority. The full new suite passed on AMD EPYC 9V74 with GCC 14.2.0 and UBSan.

The frozen corpus is
`130cafc4e0f741dbf43423fea2f5081a7eb3ea4a6d395a60726023cb7e6b895a`.
The previous unmasked arithmetic suite also passes unchanged after integration.
Native ARM64 CI and `check-x64-sse-compare-aarch64` use this recorded corpus;
ARM64 and physical Switch execution of this change have not been performed
by this lane.

Full logs remain in
`/workspace/scratch/bbd0941aa1fa/sse-unmasked-validation/compare-ubsan-final.*`
and `compare-ubsan.*`. Runtime dispatch uses the same exception staging and
operand access as the previous arithmetic family. Conversion instructions,
remaining integer SIMD forms and the other documented baseline gaps remain.
