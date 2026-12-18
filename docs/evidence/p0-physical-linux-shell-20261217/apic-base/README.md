# Physical sample 09: owner-backed IA32_APIC_BASE

Sample 09 ran the AArch64 native Skrillex runtime from `2b44e5f0109c14d5348c80a2428ae5fc019dde7c`
on the physical Switch Lite. The unchanged Linux 6.12.117 kernel passed the byte
and word INC/DEC fixes, printed its early serial banner and memory/PAT setup, then
stopped at 12,876,659 retired instructions with a system-call/MSR fault. This was
not a shell or `/init` completion. The raw sample archive SHA256 is
`05a59bce842ee9d6b45f4f8e299f5c1451eb44b9f06491ea996d6b6fcf6be28c`.

`physical-s9-decode.json` binds the actual RIP to the pinned kernel, vmlinux,
System.map, configuration and source hashes. At `ffffffff816cca95`,
`check_x2apic+0x5` is `0f 32` (`RDMSR`) with ECX=`0x1b`, IA32_APIC_BASE.
The upstream `CONFIG_X86_X2APIC=n` path calls `apic_is_x2apic_enabled()` to inspect
bit 10. The existing hosted replay already maps a real partial xAPIC at
`0xfee00000`, but the MSR dispatcher had no way to read its state.

## Supported change and limits

The existing `SkrX64Lapic` now owns `base_msr`, initialized from its actual mapped
address, BSP=1 and global enable=1. The initial global setting preserves the
previous implicit hardware-enabled device; SVR remains software-disabled at map.
The initial read therefore returns `0xfee00900` for the replay mapping. Another
mapped address is returned exactly, including its high EDX portion. An address
outside the current CPU's advertised physical width refuses instead of truncating.
Null or unmapped owners retain an explicit MSR fault.

Writes accept only the same address and BSP, with global enable unchanged or
cleared. Disable blocks fixed-edge raise, peek and accept as well as both MMIO
callbacks. The MMIO reservation remains, returning a device fault; it does not
fall through to invented RAM. Pending/in-service state remains inaccessible.
An independent interrupt source, including the hosted replay's PIC, still polls.

Relocation, BSP changes, x2APIC, reserved bits and global re-enable after disable
remain unsupported and fail before mutation. These are bounded model limits;
BSP and address are not described as architectural read-only fields. A new
Machine/device is required to restore the initial state. No APIC reset transition,
timer, LVT or IPI support is added. CPUID APIC/x2APIC bits remain zero, preserving
the existing partial-device capability report.

The bit meanings and the distinction between global and software disable follow
[Intel SDM Volume 3A, sections 13.4.3–13.4.4](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf)
and [Volume 4, IA32_APIC_BASE](https://cdrdv2-public.intel.com/874253/335592-090-sdm-vol-4.pdf).
The limited re-enable policy is explicit; it does not claim general processor
reset semantics.

## Focused validation

The new `tests/x64_system_apic_base_regression.c` starts with the exact high-half
physical witness. Compiled against unchanged `2b44e5f` production sources, it
fails that first read (`old-runtime-negative.json`, exit -6). The identical test
passes after this fix. It covers split EDX:EAX and ECX selection, nondefault
mapping, CPU width, missing owner, privilege, unknown MSRs, rejected-write
atomicity, pending-vector disable, MMIO refusal and independent source polling.

The existing small LAPIC regression also passes, covering its prior software
enable, interrupt priority, coalescing, MMIO and EOI behavior. Both builds retain
the normal `-Wall -Wextra -Werror -Wpedantic` flags. Commands and full output are
in `narrow-regression.json` and `.log`; the new target is registered for the
existing host and AArch64 checks. No broad suite or unchanged cold replay ran.

Independent review: `APPROVE_SOURCE_AND_NARROW_REGRESSION`; see `review.json`.
These local checks ran the USIR path on x86_64. The native AArch64 rebuild and
next physical attempt must establish whether the guest passes this stop. Kernel,
initramfs, CPU guards, CPUID, protected slot A and shared IPL are unchanged.
