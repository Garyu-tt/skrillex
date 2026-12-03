# Switch boot target: Hekate, Skrillex and Arch x86-64

Keep the physical host and guest boot paths separate:

1. **Physical Switch:** Hekate loads a supported **Switchroot L4T** ARM64
   host profile. Start the ARM64 Linux build of Skrillex on that host.
   The already-tested libnx homebrew NRO remains a separate Horizon smoke
   test; it is not a Hekate payload or a Linux System-mode entry point.
2. **Emulated x86-64 machine:** virtual x86-64 firmware loads
   `EFI/BOOT/BOOTX64.EFI` from the guest EFI System Partition (ESP).
   That executable is standalone GRUB for **x86_64-efi**, not an ARM
   GRUB binary. GRUB loads the Arch kernel and initramfs, then the kernel
   mounts the guest root filesystem by GPT PARTUUID.
3. **Guest OS:** start with Arch's standard x86-64 `linux` package and its
   matching initramfs on a plain GPT guest image. Keep the kernel and
   initramfs hashes in every replay report. Do not select ARM Arch for
   this guest or point the guest root at the Switch's physical storage.
   Use the [Arch 2026.12.01 x86-64 release](https://archlinux.org/releng/releases/2026.12.01/)
   as the initial reference; record the exact kernel and initramfs selected.

The host handoff and guided Hekate entry come from the selected Switchroot
distribution. See [Hekate configuration](https://github.com/CTCaer/hekate#bootloader-configuration)
[the Switchroot boot stack](https://wiki.switchroot.org/wiki/linux/linux-bootstack-documentation)
and [Arch GRUB UEFI installation](https://wiki.archlinux.org/title/GRUB#UEFI_systems).
Do not add a payload entry pointing at the NRO. Keep any host test on a
separate SD card from the current Switch installation.

## Build the guest boot tree (no disk writes)

Install or provide GRUB's `x86_64-efi` modules and host utilities. Supply
boot files from a known Arch x86-64 release and the PARTUUID of the *guest*
root partition. The output is a new directory, not a mounted-device target:

```sh
python3 tools/linux/make_arch_grub_bundle.py \
  --kernel path/to/vmlinuz-linux \
  --initramfs path/to/initramfs-linux.img \
  --root-partuuid YOUR-GUEST-ROOT-GPT-PARTUUID \
  build/arch-guest-esp
(cd build/arch-guest-esp && sha256sum -c SHA256SUMS)
```

The reproducibility checkpoints are: host entered; guest firmware loaded
the actual GRUB EFI executable; GRUB loaded the pinned x86-64 kernel and
initramfs; the kernel ran `/init`; the Arch root mounted and reported
`uname -m` as `x86_64`. A console marker emitted by the direct kernel replay
tests the kernel and is not evidence that GRUB ran.

## Implementation boundary

The current System runner has prepared AMD64 paging, local APIC and
a VirtIO-MMIO block device, but does not yet expose a guest EFI system
table, EFI memory map or a firmware-visible boot disk. The first GRUB
reference test should use QEMU/OVMF and a separate guest disk; success in
that reference does not mean Skrillex itself can load GRUB. Missing
Skrillex pieces are the ARM64 host launch frontend, the guest EFI
firmware or a compatible boot-services bridge, and a boot disk that both
GRUB and the Arch kernel can read. The direct bzImage replay remains
valuable while the GRUB path is implemented separately.
