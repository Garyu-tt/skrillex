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

The read-only EFI Block I/O backend now encodes the x86-64 revision-1
protocol and media records, and preflights bounded sector reads into
guest RAM without dispatching MMIO. It does not install a protocol,
provide callable firmware stubs, translate guest virtual buffers, or
make GRUB callable. The host and AArch64 Block I/O unit fixture is
separate from either of the reference boots below.

There is also a serializer for the x64 EFI System Table and Boot Services
table, with checked guest pointers and IEEE CRC32 headers. It emits wire
records only: callers must supply already mapped guest addresses and
executable service stubs. It does not expose a guest firmware entry point
or make the Arch GRUB binary runnable inside Skrillex yet.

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

### Bounded real GRUB entry probe (not a boot)

Given an Arch package with GRUB 2:2.16-1 and x86_64-efi modules, create a
minimal, genuine GRUB image in a scratch directory (not on the Switch):

```sh
printf '%s\n' 'echo SKR_GRUB_REAL' > marker.cfg
grub-mkimage -O x86_64-efi -d /usr/lib/grub/x86_64-efi \
  -p /boot/grub -c marker.cfg -o BOOTX64.EFI normal echo part_gpt fat
make build/uefi-grub-probe
build/uefi-grub-probe BOOTX64.EFI
```

The example image SHA-256 is
`7f1609db16ff6069c29d80a9b005038ca24d53fd179c7307197bbb68cbac64b3`.
The probe uses the checked EFI relocation loader, maps each section according
to its attributes, and enters the guest at the x64 EFI entry point. It reports
the guest stop, RIP, and bytes. Exit 10 means execution stopped without the
probe's expected EFI return; neither loading the image nor retiring startup
instructions proves that GRUB printed the marker or booted a kernel.

The probe has no disk, real device handles, or `ExitBootServices`. It
backs the five memory calls with checked scratch RAM: AllocatePages,
FreePages, GetMemoryMap, AllocatePool and FreePool. Its changing map is
only for the fixture, not a complete firmware memory map. The Simple
Text Output diagnostic appends a bounded transcript to guest RAM and
escapes control bytes rather than issuing terminal actions.

The [Runtime Services table][uefi-rt-table] has a valid header and distinct
stop points for its slots. No runtime service returns. With the pinned
example GRUB image, both reference and AArch64 modes complete seven memory
calls and report:

```text
runtime-trap slot=6 action=stop-before-return
runtime-get-variable name=SecureBoot vendor-guid-le=61dfe48bca93d211aa0d00e098032b8c status=not-serviced
memory-calls=2/1/1/2/1 errors=0/0/0/0/0 map-key=7
```

The diagnostic inspects only the bounded guest-memory name and GUID, not
the variable data or the host's variable store. A request for SecureBoot
is not evidence that Secure Boot is enabled or disabled. The probe must
not supply a fabricated trust state or continue boot with unknown policy.
This run does not reach GRUB's marker or launch a kernel.

[uefi-rt-table]: https://uefi.org/specs/UEFI/2.11/04_EFI_System_Table.html#efi-runtime-services-table

The separate loaded-image fixture exercises the
[EFI Loaded Image Protocol](https://uefi.org/specs/UEFI/2.11/09_Protocols_EFI_Loaded_Image.html)
through the guest's `HandleProtocol` slot. It describes only the in-memory
EFI image: there is no source device, device path, or unload callback. The
test makes one successful lookup and three rejected ones (unknown GUID,
null handle, and an output in read-only image code). It checks that failed
lookups leave the sentinel output alone and that EFI returns success
after all checks. Run `make check-uefi-grub-loaded-image` on an x86-64 build
host with GNU binutils. The generated fixture also runs under the AArch64
native probe. Pinned GRUB still stops before returning from its SecureBoot
request; it does not reach this new lookup in the real-image test.

The read-only GPT volume code validates the primary header and partition
array CRCs, then selects one nonempty entry within the disk's usable range.
It presents a partition-relative Block I/O view (LBA 0 is the first
partition sector and the media record marks a read-only logical partition).
It can encode the [GPT media device path](https://uefi.org/specs/UEFI/2.11/10_Protocols_Device_Path_Protocol.html)
and optionally an absolute FilePath node such as `\EFI\BOOT\BOOTX64.EFI`.
It never treats the path as a host filename, repairs GPT, or opens hardware.
The optional probe argument `--volume diskimage` attaches the first
validated GPT partition to a guest handle. Only a small regular file
(128 MiB maximum) is accepted, and it is read only at startup. The
EFI Loaded Image record supplies the device handle but no file path:
the probe did not boot its EFI image from the volume. The guest can
look up Device Path and read-only Block I/O on the handle. `ReadBlocks`
validates the media ID, LBA range, length and writable guest RAM; write
requests return `EFI_WRITE_PROTECTED`. Reset and flush are unsupported.
Run `make check-uefi-grub-volume` to exercise this guest Microsoft ABI
path through a compact GPT fixture. There is still no filesystem
protocol or kernel launch; genuine GRUB stops earlier on its runtime
variable request.

## Direct-entry checkpoint with the stock Arch kernel (not GRUB)

An independent diagnostic starts the published release's unmodified x86-64
bzImage at its AMD64 entry. There is no EFI firmware, GRUB, initramfs, PCI
bus or real disk in this probe. Use a trusted local copy of the release
kernel. The SHA-256 below identifies the tested bytes, not a replacement
for release-signature verification.

```sh
test "$(sha256sum vmlinuz-linux | cut -d ' ' -f1)" = \
  071e7c01602601f2b04af4a60fa180b103aedbba6e2c921089390b758f33e941 || exit 1
make build/bzimage-entry-probe check-bzimage-entry-probe
rc=0
build/bzimage-entry-probe vmlinuz-linux || rc=$?
test "$rc" = 10
```

The kernel came from the [Arch 2026.12.01 release archive][arch-20261201]
(`arch/boot/x86_64/vmlinuz-linux`, package `linux 7.3.6.arch1-2`). The host
USIR run started at `0x1000200`, reached the 65,536 retired-instruction
limit at `0x53eb5e7` after relocating, and reported RAM digest
`d679fbb757447dac`. There is no `/init` milestone. Exit 10 means that the
bounded experiment stopped; compare the stop reason and logs, not only
the exit code. Invalid input or an unavailable execution mode returns 2.

On an AArch64 Linux host, build the same target and add `native` to select
the AArch64 execution backend. Compare the stop, register and memory
diagnostics separately from the backend-specific block and slice counts.
Under QEMU 10.0.13, the AArch64 backend ran 52,314 native blocks and
matched the host stop, registers, RAM and local APIC diagnostics.
This does not test the Switch.
The CLI's synthetic fixture independently checks that entered guest code
can read its boot parameters, plus rejection of malformed or unsupported
inputs.

[arch-20261201]: https://archive.archlinux.org/iso/2026.12.01/arch/

The optional `--deep` mode caps the run at one million retired instructions
and 4,096 work slices. It reports guest instruction bytes at an unsupported
stop via a non-mutating executable page-table walk. On the pinned release
kernel the original runner stopped at retired instruction 328,337, RIP
`0x53ed435`, on the alignment NOP `66 66 2e 0f 1f 84 00 00 00 00 00`.
After handling that NOP as padding without accessing its apparent memory
operand, the probe reaches 530,226 retired instructions, loads the kernel's
page-table root (`CR3=0x5452000`), and stops at `0x53d91ac` on
`ff 74 24 58` (`PUSH QWORD PTR [RSP+0x58]`). This remains a direct-entry
checkpoint with no GRUB, physical Switch, or `/init` claim.

The next step supports the guest System-mode qword memory form of `PUSH`.
It stages the source before modifying RSP and checks both the source and
stack destination before committing the write. The pinned kernel now passes
that instruction and reaches the one-million-instruction probe cap at
`0x53eb5ee`, with `CR3=0x5452000` and RAM digest `37f26029ca47d454`.
This is a probe limit, not a newly identified unsupported instruction.
