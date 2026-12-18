# Independent MMX comparison and packing review

**PASS — no blocking production findings.** Reviewed frozen commit `8d3b2d7af2cbe5f7c614a98c42d7eda7c1c9a9e6` on base `fef2a1c868778eee21c735a48b9e924782edfc3d`. All 15 source/input seals matched before and after the checks. No source was changed.

The production delta is limited to the comparison/packing/unpacking helper and decoder admission/operand width. The existing MMX executor and enum values remain unchanged. I checked signed ordering by sign-bit transformation, lane masks and shift bounds, left/right packing order, signed inputs for PACKUSWB, saturation endpoints, low/high interleave order, and the 32-bit memory width of PUNPCKLBW/LWD/LDQ. The executor reads exactly the decoded width, starts the accumulated operand at zero, checks the complete RAM span before state mutation, and retains the established #UD → #NM → pending #MF ordering. Prefix separation, REX register-bank limits, physical x87/MMX aliasing, and unchanged CPUID were inspected.

## Independent execution

- Fresh O0 build of diagnostic and default-disabled targets: PASS. The owner's native corpus re-executed 450,816 arithmetic cases with its pinned digest, 135 native footprint probes, and 16,890 guest cases.
- A separate MM6/MM7 AMD64 oracle, compiled at O3 with UBSan and recovery disabled, checked **3,145,728** packed dword comparison/packing cases. It sweeps every low 16-bit value across four upper-word/sign classes and four right-hand alternatives for PCMPGTD, PCMPEQD and PACKSSDW. PASS.
- **105** independent guest cases cover every nonempty combination of CR0.EM, CR0.TS and pending unmasked x87 exception across all 15 operations. They confirm #UD before #NM before #MF, with no operand MMIO, A/D changes or FP-state changes.
- **120** independent guest cases map physical RAM regions of only 1–8 bytes. The three low-unpack memory forms succeed with four bytes; all other forms require eight. Short regions fail before FP-state or A/D mutation. This checks physical mapping boundaries separately from page translation.
- **3** independent native head-guard probes protect the lower 32 bits while leaving the upper 32 bits readable for PUNPCKHBW/HWD/HDQ. Every child faults with SIGSEGV. Together with the owner's tail-guard probes, this supports the complete 64-bit high-unpack operand footprint on the tested AMD64 host.

Exact argv, exits, timing and stdout/stderr hashes are in `commands.json`; source seals and the reviewed commit are in `result.json`. Standalone independent sources are `dword_oracle.c`, `controls.c`, and `high_unpack_head.c`. Build products are local scratch artifacts and should not be copied into the Git evidence packet.

This review covers the declared diagnostic instruction family. It does not qualify full MMX/SSE readiness, guest SMP, physical Switch execution, or a full operating-system boot.
