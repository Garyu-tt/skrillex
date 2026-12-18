# Isolated AMD64-v1 fault-finding probe

This opt-in experiment continues an unchanged stock guest beyond the two
already established boot gates: no FPU when the current default feature mask
is used, and the original glibc's ISA rejection with only the old partial-FPU
override. Repeating either unchanged run cannot identify the next required
instruction.

`SKR_DIAGNOSTIC_PROBE_AMD64_V1` enables the baseline CPUID bits only in a
separately built, clearly marked diagnostic runner. It requires the x87 and
SSE numerical backends plus unmasked SSE exception handling. The normal
CPUID, existing build recipes and release qualification are unchanged.
The runner emits `SKRILLEX_EXPERIMENTAL_AMD64_V1` before processing inputs.

The profile is explicitly incomplete: remaining instruction families and
addressing/exception corners are tracked in the component handoffs. A
successful guest step does not certify the whole ISA. A stopped instruction
must be recorded with the existing fault fingerprint and fixed in Skrillex;
guest kernel, libc, KDE, Mesa and applications remain unchanged.

Use a fresh private RAM/COW run with exact source/build/input identities and
the existing physical rollback rules. Preserve the previous S31 attempt.
Do not promote this switch to any default, claim baseline feature acceptance,
or identify a synthetic/diagnostic frame as the desktop. Physical whole-guest
execution, a rendered KDE session, input and acceleration remain separate
observations that must actually be measured.
