# Virtual Intel MSR contract

Base: root `5b81ec8a444cb979eed06b532bd88afccb969be4`; root owns the separate
experimental-only GenuineIntel CPUID change. This lane performs no boot/device work.

## Virtual microcode revision

MSR 0x8b (BIOS_SIGN_ID) now exposes a fixed virtual revision zero. Zero clears
are accepted; nonzero signature/reserved writes are rejected without state change.
With a fixed zero revision, the initial, cleared and CPUID.1-latched values are
identical, so no host microcode state or persistent latch field is needed.
No CPUID feature bit or default vendor changes in this lane.

The helper regression checks each of 64 nonzero write bits and unchanged revision.
The guest runner executes the actual zero WRMSR -> CPUID.1 -> RDMSR sequence and
verifies zero EDX:EAX, exact retirement/RIP, preserved CR2 and untouched stack.
Both existing helper/system syscall regression targets pass.

## Exact Linux 6.8 source audit

Primary source: `torvalds/linux` tag `v6.8`, fetched through the GitHub connector.
The full selected source files are preserved under
`/workspace/scratch/bbd0941aa1fa/intel-vendor-audit/linux-v6.8/`.

* `arch/x86/kernel/cpu/intel.c` blob `40dec9b56f87db8348c1a242330f243c22c5199d`:
  `early_init_intel` calls the revision sequence for family >=6; `init_intel`
  calls `init_ia32_feat_ctl` and `init_intel_misc_features` unconditionally.
* `arch/x86/include/asm/microcode.h` blob `695e569159c1d1fcbf469f8fe8ce1a0f366df996`:
  revision sequence is zero WRMSR 0x8b, CPUID.1, then RDMSR 0x8b.
* `arch/x86/kernel/cpu/feat_ctl.c` blob `03851240c3e36d4ed5e9ad250eee76410830d6e9`:
  first action of `init_ia32_feat_ctl` is safe read of FEATURE_CONTROL 0x3a;
  a guest #GP lets the kernel clear unsupported VMX/SGX and return.
* `init_intel_misc_features` first safely probes 0x140 and returns on failure.
  Returning a synthetic zero would instead enter further probes/writes.

Family6/model0 skips the early 0x1a0 model>=0xd accesses and the microcode
platform-id0x17 model>=5/family>6 read. Leaf1 ECX and leaf7 are zero, so those
features must not be inferred merely from the recognized vendor.

* `arch/x86/events/intel/core.c` blob `3804f21ab0494f90effb7399210524ba17c73b43`
  falls back to `p6_pmu_init` without ARCH_PERFMON. That function, in
  `arch/x86/events/intel/p6.c` blob `408879b0c0d4e41c56906d2464734279c9360f7e`,
  rejects model0 with `-ENODEV` before PMU MSR operations. No synthetic PMU
  register is needed for this path.

## Architectural MSR faults

Unsupported or invalid RDMSR/WRMSR now enter #GP(0) through the existing staged
IDT/GDT/TSS/frame implementation. The privilege check precedes all MSR access,
including the special TSC path. The fault saves its original RIP and RF, does
not retire, preserves CR2 and does not publish a rejected read/write. A valid
handler may adjust the saved RIP and IRET; absent/invalid exception delivery
returns `SKR_X64_RUN_INTERRUPT_FAULT`. No catch-all zero values are introduced.

A local retirement guard, matching existing divide/FP fault guards, stops a
handler which immediately faults on another MSR without retiring anything.
This is a bounded runner limitation, not a new claim of complete double-fault
emulation. CPL0 and CPL3 are the existing supported system privilege levels.
SYSCALL/SYSRET and non-MSR privileged-instruction outcomes are unchanged.

## Validation of the second change

`x64-system-syscall` includes 84 atomic refusal cases (unknown 0x3a/0x140/0xce/
0x2badca11, every nonzero 0x8b write bit, CPL3 known MSRs/TSC), seven real
CPL0/CPL3 frame-and-IRET recovery cases, ignored upper GPR halves, and bounded
nested faults. Each refusal compares all fixture RAM after warming fetch A
bits, all GPRs/flags/RIP, syscall state and CR2. Recovery inspects all six frame
qwords before an extable-like skip and return. The faulting instruction retires
zero; only the handler and resumed NOP consume the budget.

Optimized reference and UBSan (`-fsanitize=undefined`, no recovery) both pass,
including the existing 128 canonical-paired syscall rounds. Existing
`x64-syscall`, `x64-system-fs-gs`, `x64-system-apic-base`,
`x64-system-mmu-controls`, `x64-system-privilege`, `x64-system-fault`,
`x64-interrupt`, and default `x64-system-cpuid` also pass. Stale MSR failure
expectations now explicitly require vector13; unrelated privilege/syscall
expectations remain intact. CPUID TSC implicit-prefix cases retain coverage.

Peer `/root/sse_baseline` independently reviewed production staging, privilege
priority, entry/retirement and CR2 handling; no blocker found. No full guest
boot or AArch64 execution is claimed here; root owns the combined physical
candidate. Full build/run logs remain in
`/workspace/scratch/bbd0941aa1fa/msr-contract-logs/`; compact run evidence is
committed alongside this handoff. Root's separate vendor change is not in this
lane and the full diagnostic CPUID sentinel issue is outside this patch.

Follow-up full-profile host check also passes: fresh numerical libraries,
`TRACK_OS_XMM`, `X87_SOFTFLOAT`, `SSE_SOFTFLOAT`, `SSE_UNMASKED`, and
`PROBE_AMD64_V1` (each with the `SKR_DIAGNOSTIC_` prefix), `-UNDEBUG`, and the
target-owned canonical-pair flag. See `gp-diagnostic.log`. This checks the
original lane vendor as well as the new MSR paths; root supplies the separate
GenuineIntel change. Exoboot's upcoming fresh AArch64 control must require this
fixture's new #GP marker twice (reference and native) plus the final AArch64
syscall success line. Build/run limits proposed to the builder owner: 360/120s.
