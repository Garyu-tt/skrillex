# Switch boot target: Hekate, Skrillex and Arch x86-64

The [pre-OS product target](https://github.com/Garyu-tt/skrillex/issues/346)
starts Skrillex below the guest OS, with no installed host Linux required.
Ordinary Hekate boot remains the default with Skrillex disabled; translated
boot is opt-in. The resident path is a target, not a result of any host lab
below. No end-to-end pre-OS boot of signed GRUB and Arch through Skrillex
has been verified.

Keep the development host and guest boot paths separate:

1. **Linux-host development path (not the pre-OS target):** Hekate loads
   a supported **Switchroot L4T** ARM64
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

The general System runner has AMD64 paging, a local APIC and a
VirtIO-MMIO block device. It still lacks a complete EFI firmware path
and a boot disk that both GRUB and the Arch kernel can read. The native
host lab below supplies only a fixture-specific subset of EFI. Keep
the reference disk boot and the direct bzImage replay as separate tests.

| Evidence lane | What counts | Not established by that lane |
| --- | --- | --- |
| Direct bzImage replay | Exact kernel and initramfs hashes and the observed kernel stop or init marker | GRUB, EFI disk boot, or pre-OS launch |
| QEMU/OVMF disk control | Firmware loads GRUB from the guest ESP and Arch reaches its own init | Skrillex firmware or execution on Switch |
| Skrillex signed-GRUB host lab | Signature verified with the pinned inputs and the exact observed EFI checkpoint | A GRUB menu, usable guest disk, Arch handoff, or resident execution |
| Target pre-OS end-to-end | One run: pre-OS entry, verified signed GRUB from guest disk, pinned Arch kernel and initramfs, and the x86-64 Arch root reaching init | NOT RUN; do not combine separate lab results to pass this row |

## Skrillex-native signed GRUB checkpoint (Linux host lab only)

The opt-in host preflight runs a pinned, signature-verified Debian GRUB
with a deliberately small simulated EFI table and arena. This is separate
from the QEMU disk boot below and from direct Ubuntu kernel replay. It
does not provide a boot disk to this GRUB executable.

On a Linux host with the C toolchain, OpenSSL development files, Python
and `sbverify`, use the image and CA from the exact authenticated Debian
packages listed in
[`debian_grub_preflight.py`](../experiments/efi_host/debian_grub_preflight.py).
Use paths to the extracted inputs, not a physical disk:

```sh
make build/debian-grub-entry build/debian-grub-map
python3 experiments/efi_host/test_debian_grub_preflight.py --next-service \
  /path/to/grubx64.efi.signed /path/to/debian-uefi-ca.der
```

The test requires the signed fixture to reach the first FreePages and
FreePool returns, then stop at 1,962 retired instructions. The trace
records a zero base register for the observed indirect call; the lab
does not populate Runtime Services. The test separately requires the
altered fixture to be rejected before entry. Neither the test exit code
nor `Preflight passed` indicates a GRUB menu, verified Arch handoff, or
physical Switch boot. Do not substitute trust variable values to advance
this trace, and keep host signature verification enabled.

## Separate Ubuntu EFI diagnostic (not a boot result)

The [pinned Exoboot diagnostic job](https://github.com/Garyu-tt/exoboot/actions/runs/47696346539/job/146230098389)
pairs Exoboot `c20f03a91dec63cab2ba3c40760b32fa40c83f69`
with Skrillex `0e2edf586b41e7d48c774623d9a4163858a62f6a`.
The input is an Ubuntu amd64 EFI image with SHA-256
`83c9ad01c3198d234cdf451e416bb10f969c369b04855be1b5bcf9133b0c13cd`.
Both invocations stop on an unsupported guest instruction after
8,183,912 retired instructions and 12 EFI calls. A green diagnostic
job records that stop; it is not kernel entry or an init marker.

This direct EFI image is neither the signed Debian GRUB image in the
previous section nor the Arch guest disk below. Keep its input hash,
two repository revisions and terminal marker together. To move the
signed-GRUB row forward, collect a new trace from that same signed GRUB
path showing its menu and a read from the pinned guest disk; neither
event can be borrowed from an Ubuntu EFI or QEMU/OVMF trace.

## Reference boot verified with QEMU and OVMF

A disk-only QEMU 10.2.1 / OVMF run loaded the standalone GRUB 2.14
executable from a FAT32 ESP on a GPT image. No QEMU `-kernel`, `-initrd`
or network boot option was used. The serial log showed the firmware
starting the disk's boot option, the GRUB menu, Linux identifying the
`BOOT_IMAGE=/vmlinuz-linux` argument, and then:

```text
Run /init as init process
SKRILLEX_INIT_OK
```

This control used the x86-64 WSL test kernel
`6.18.33.2-microsoft-standard-WSL2` and the minimal archive from
`tools/linux/make_smoke_initramfs.py`. The second GPT partition was
empty: the smoke `/init` runs in RAM. The menu label names the intended
Arch profile, not the kernel actually used for this control. This
verifies the produced EFI bundle in QEMU, not Skrillex firmware or
booting Arch on the physical Switch.

To reproduce the control, use a **new regular file** as a GPT disk image
with a FAT32 ESP containing the whole bundle tree. Create a second
partition with the PARTUUID supplied to the bundle generator. Copy the
OVMF variable template to a writable regular file in the test directory
and launch with:

```sh
qemu-system-x86_64 -M q35 -accel tcg -m 1024 -smp 2 \
  -drive if=pflash,format=raw,unit=0,readonly=on,file=/path/to/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,unit=1,file=guest-vars.fd \
  -drive if=none,id=guestdisk,format=raw,file=guest.img,snapshot=on \
  -device ide-hd,drive=guestdisk,bootindex=1 -boot strict=on \
  -display none -monitor none -serial file:serial.log -nic none -no-reboot
```

A matching `SKRILLEX_INIT_OK` line is the test success condition. The
minimal smoke process deliberately waits instead of powering off; stop
the virtual machine after the marker. Validating actual Arch additionally
requires its own matching kernel and initramfs, a populated root partition
and proof that the guest boots from it.

## Arch live reference profile

The Arch 2026.12.01 ISO is usable as a read-only live root on a second
guest drive. Verify its SHA256 against the [official release](https://archlinux.org/releng/releases/2026.12.01/).
Extract the kernel and initramfs from `arch/boot/x86_64/` on that ISO.
Use the ISO filesystem ID from `loader/entries/01-archiso-linux.conf`
rather than passing an installed-root PARTUUID:

```sh
python3 tools/linux/make_arch_grub_bundle.py \
  --kernel extracted/arch/boot/x86_64/vmlinuz-linux \
  --initramfs extracted/arch/boot/x86_64/initramfs-linux.img \
  --archiso-search-uuid 2026-12-01-16-10-24-00 \
  build/arch-live-esp
(cd build/arch-live-esp && sha256sum -c SHA256SUMS)
```

For the Q35 control above, use a FAT32 ESP large enough for the official
initramfs. Put the GPT boot disk on `bus=ide.0` with `bootindex=1`;
add the verified ISO as a read-only CD drive on `bus=ide.1`, without a
boot index. The OVMF boot option must start the GPT disk, not the ISO.
The sole purpose of the ISO drive is to supply the live root filesystem.
Do not pass a kernel or initramfs directly to QEMU.

The Arch reference mounted the ISO from `/dev/sr0`, mounted its SquashFS
root and ran Arch's systemd as PID 1. This is a live Arch boot in QEMU,
not an installed Arch root and not a boot inside Skrillex.
