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

## Stock-loader vendor discovery correction

The completed hosted ac46 probe reached original `/init`, but original glibc
2.39-0ubuntu8.8 still rejected its baseline-only libc with raw leaf1 EDX0780a171.
The original ISA classifier fixture seeded its usable mask and therefore did
not cover vendor dispatch. The exact original initializer skips leaf1 for the
unknown `SkrillexCPU!` vendor: its query trace is0,7,7, raw/active bits stayzero,
and the original property gate rejects. A vendor-only test control selects
`GenuineIntel`; the original code then queries leaf1, derives active07808110,
and accepts ISA1 without seeding raw/active state or modifying guest code.

The explicit experimental profile now describes a recognized virtual Intel
baseline CPU, family6/model0, with the same feature mask. This identifies the
virtual CPU contract, not the physical ARM host. No SIMD capability was added
by this correction. The conservative default keeps its original vendor and
its compiled CPUID text remains byte-identical. Recognized-vendor kernel MSR
paths must also be qualified before the next whole-guest run.

Primary implementation: [glibc2.39 cpu-features.c](https://github.com/bminor/glibc/blob/glibc-2.39/sysdeps/x86/cpu-features.c),
`init_cpu_features`, `get_common_indices`, and `update_active`.
The full original-byte initialization witness is maintained separately from
the earlier classifier-only test; the latter cannot establish loader admission.

Physical S32 had the same CPUID implementation and original libc, so its owned
runner was identity-checked and stopped at20:53:18UTC (raw143). It was not
observed failing at `/init`; its logs/COW are preserved as an intentional stop
based on the independently reproduced blocker. No KDE result is claimed.
