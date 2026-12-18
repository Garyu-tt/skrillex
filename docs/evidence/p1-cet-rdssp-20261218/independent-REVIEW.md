# Independent RDSSPD/Q compatibility review

No blocking defect found in source `x64_lift.c` SHA256
`312f382f91d639443efef6c69a6fa3fb253ad496bd5109d3d3216cfcbc5d59c2`
for the existing CET-disabled profile. Reviewed regression source SHA256
`5109e891dd045ae60d2381474d81a98de1be0338fc822022bda5498a39f7dbab`.
No production/test source was changed and no hardware or repeated expensive
test execution was performed by this reviewer.

The new decode path accepts a leading mandatory F3, optional single REX,
0F1E and only ModRM register /1 (`c8..cf`). Existing prefix parsing rejects
LOCK before this path; the existing exact ENDBR64 handling remains earlier.
Incomplete opcode/ModRM lengths return incomplete before accessing absent
bytes. The unchanged generic prefix path still refuses additional legacy
forms; those are implementation limits, not asserted ISA-invalid encodings.

The [official Intel SDM](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1843),
RDSSPD/RDSSPQ, Vol. 2B 4-558, specifies no operation when shadow stacks are
disabled or CET is unsupported. Its destination assignment occurs only under
the corresponding enabled supervisor/user CET condition; no flags change.
Therefore X64_NOP must preserve the entire destination, including upper halves
for nominal r32. Writing zero, reading a nominal SSP or zero-extending r32
would be wrong in this profile. CR4.CET remains rejected and CPUID7 exposes no
CET, so the profile cannot transition to the active-shadow-stack semantics.

The native/table tests cover 136 accepted encoding forms, CPL/flag combinations,
unchanged GPR/control state, noncanonical RSP without operand access, truncated
inputs and refused prefix/opcode variants. The original loader tail is a
meaningful narrow before/after witness. It does not by itself identify the
redacted full-run F3 fault; actual executable fingerprint comparison remains
the required attribution step.

The official full-PDF direct-open tool returned an accessibility error; the
official indexed source returned the full instruction subsection, including
encoding, operation, flags and LOCK exception. The earlier official 782156
PDF section at page1282 independently returned the same disabled-CET semantics.
Exact file identities and review scope are recorded in `review.json`.
