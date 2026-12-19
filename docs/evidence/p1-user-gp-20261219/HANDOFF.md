# CPL3 CLI/STI/HLT: diagnostic guest #GP recovery

The diagnostic system runner stopped the whole guest on user CLI, STI or HLT
with `SKR_X64_RUN_PRIVILEGE_FAULT`. In the admitted long-mode, IOPL=0 profile,
these instructions must instead enter the guest's #GP(0) handler. The source
does not admit nonzero IOPL or CR4.PVI, so this change does not pretend to
implement the other privilege/virtual-interrupt modes.

This is an independently reproduced userspace boundary defect. It is not
claimed to be an observed S34 stop: S34/native06 remained running and was not
modified or restarted by this lane.

## Before and after

Baseline is local `ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7`. Witness commit
`89e4038cc2006fe0a82f8da7d00dae7bd1604839` added the regression before any
production change. On this host, actual x86-64 CLI/STI/HLT each raised trap 13
with error code zero; the signal handler inspected the real OS ucontext and
skipped the one-byte faulting instruction. The diagnostic guest witness then
failed its required delivery assertion. The ordinary profile control passed.
The raw before outputs are preserved here.

The correction is limited to `SKR_DIAGNOSTIC_TRACK_OS_XMM`. Three CPL3
dispatch cases use the existing staged #GP helper, which already handles
invalid/privileged RDMSR/WRMSR. The helper and its local retirement guard have
generic names; their implementation is unchanged. No state ABI, CPUID bit,
guest image, page permission, or runtime clock changes.

The default CLI/STI/HLT refusal remains. An optimized host comparison of
`source/x64_run.c` before/after produced byte-identical default `.text`, SHA256
`fc7318039d97d39793669e277e4de83a5c849160ff5360b080b5295ff79bab1f`.

## Executed controls

`make BUILD_DIR=build-user-gp check-x64-user-gp` passes with assertions enabled.
The diagnostic regression contains 21 cases per guest backend:

- Twelve delivery/recovery cases: all three opcodes, IF clear/set, and mapped
  or absent user stack. The actual TSS.RSP0 frame saves error 0, original RIP,
  CS/SS/RSP, flags and RF. The forbidden instruction retires zero; CR2 stays
  unchanged, STI creates no shadow, and HLT does not halt the guest.
- The actual guest handler reads its error code, edits the saved RIP, discards
  the error word, executes IRETQ and reaches subsequent user instructions.
- Three absent-gate cases preserve GPRs, flags, RIP, CR2, stack, descriptor
  bytes and page-table bytes after warming the legitimate fetch Accessed bits.
- Three instruction-fetch #PF cases precede opcode #GP delivery.
- Three immediate handler RDMSR faults preserve the existing zero-retirement
  guard and stop without constructing a second #GP frame.

The ordinary profile runs the same applicable 18 cases and preserves its
existing refusal. Both profiles also pass UBSan with no recovery. Existing
system-privilege and system-syscall regressions pass in ordinary and
TRACK_OS_XMM profiles; the latter includes 84 atomic MSR refusals, seven real
frame/IRET recoveries and the existing nesting guard. Existing PF continuation
controls pass in the ordinary profile.

Full raw local output is under `validation/user-gp/`; selected logs and their
hashes are in `qualification.json`. The original build commands are retained
in the copied logs. Only the guest reference backend ran in this x86 host
environment. The native host oracle is independent x86 instruction execution,
not AArch64-translated guest execution or Switch qualification.

## AArch64 gate for the parent

Targets: `$(BUILD_DIR)/aarch64/x64-user-gp` and
`$(BUILD_DIR)/aarch64/x64-user-gp-default`. The diagnostic target accepts the
full five-flag profile via CPPFLAGS and its fresh numerical libraries via
LDFLAGS. It adds TRACK_OS_XMM, GNU signal declarations, assertions and static
linkage; it requires no runtime arguments. Both exact diagnostic markers must
appear once:

```text
CPL3 CLI/STI/HLT reference: precise #GP recovery, atomic refusal, fetch priority PASS
CPL3 CLI/STI/HLT native: precise #GP recovery, atomic refusal, fetch priority PASS
```

The default markers use `default refusal and fetch priority unchanged PASS`.
The old system-privilege regression now explicitly expects failed #GP entry
for its deliberately absent gate in the diagnostic profile, while keeping
the old ordinary-profile assertion. AArch64 and physical execution remain for
the parent integration; no such result is asserted here.

## Primary architecture sources

Intel instruction references define CLI/STI #GP(0) when CPL exceeds IOPL
without PVI, and HLT #GP(0) whenever CPL is nonzero. Their 64-bit exception
behavior follows the same rules:

- https://intel.github.io/SDM/instruction/CLI.html
- https://intel.github.io/SDM/instruction/STI.html
- https://intel.github.io/SDM/instruction/HLT.html
- Intel SDM Volume 2, HLT and CLI/STI instruction pages:
  https://cdrdv2-public.intel.com/671110/325383-sdm-vol-2abcd.pdf

Limits: other privileged opcodes, invalid LOCK encodings, complete #DF/nested
exception emulation, nonzero IOPL and virtual-interrupt modes are outside this
change. The pre-existing local #GP guard is a conservative execution bound,
not a claim of architectural double-fault handling across runner calls.
