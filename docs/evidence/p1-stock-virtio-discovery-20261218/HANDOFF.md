# Stock Ubuntu virtio discovery audit

No guest files, original images, initrd, kernel configuration, runtime or
equipment were changed. This audit used retained local records and read-only
inspection of the original files on the existing Linux VM. It launched no
guest or hardware experiment. Full VM evidence remains under
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-virtio-discovery-audit-01`.

## Conclusion

No missing PCI/ACPI/DT discovery mechanism is indicated. The replay supplies
standard command-line virtio-MMIO platform devices, and this exact Ubuntu
kernel has the MMIO parser/transport, block driver and ext4 built in. GPU and
input modules are on the immutable root filesystem and can be coldplugged by
its ordinary udev/systemd machinery after the root switch. Their absence from
the initrd is not a circular dependency for mounting this root disk.

This establishes the supported static discovery path. It does not demonstrate
successful current S33 driver probing, virtqueue I/O, root mount, DRM nodes,
VirGL negotiation, a displayed frame, or input delivery.

## Original-file evidence

Kernel SHA256 is `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be`.
The preserved binding proves its bytes equal `/boot/vmlinuz-6.8.0-151-generic`
inside the immutable root image and match installed package metadata.
`/boot/config-6.8.0-151-generic` SHA256
`2a95703373dff24b38861577b0cd79869e2fd7470ed532dca4ec34b37a7701b4`
was rechecked from its saved exact text, including the matching
`linux-modules-6.8.0-151-generic` package MD5 entry.

| Function | Exact configuration / availability |
| --- | --- |
| Transport | `CONFIG_VIRTIO=y`, `CONFIG_VIRTIO_MMIO=y`, `CONFIG_VIRTIO_MMIO_CMDLINE_DEVICES=y` |
| Root disk | `CONFIG_VIRTIO_BLK=y`, `CONFIG_EXT4_FS=y`, devtmpfs enabled |
| Graphics | DRM/KMS/shmem helpers built in; `CONFIG_DRM_VIRTIO_GPU=m`, KMS enabled |
| Input | `CONFIG_VIRTIO_INPUT=m`; evdev/VT built in |
| Compressed modules | Zstd module compression and in-kernel decompression enabled |

The expanded initrd was freshly stream-hashed as
`fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874`
(38,792,704 bytes). Its two unchanged CPIO archives contain 528 entries
including trailers and 148 module files. No virtio-gpu/input module is present;
`modules.builtin` explicitly lists `virtio_mmio` and `virtio_blk`.
The ordinary initramfs-tools `/init` mounts devtmpfs, starts udev, handles
`root=`, mounts the root filesystem and executes `run-init`.

Read-only ext4 superblock inspection confirms root UUID
`8f40a6a7-43c6-40df-8fe1-000000000002`, exactly matching the guest command line.
The image's identity still matches the prior complete-hash audit of
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`;
the 3 GiB image was not rehashed. Stat identity remained unchanged.

The rootfs contains `virtio-gpu.ko.zst` (48,967 bytes), its sole listed module
dependency `virtio_dma_buf.ko.zst` (2,506), and `virtio_input.ko.zst` (7,492).
Its aliases map virtio IDs 0x10 and 0x12 to GPU and input. Standard
`80-drivers.rules` loads the MODALIAS through kmod. The enabled
`sysinit.target.wants/systemd-udev-trigger.service` link points to the ordinary
unit which triggers all device/subsystem add events before `sysinit.target`;
thus devices first seen in the initrd receive a rootfs coldplug pass too.

## Actual platform path

The runner prefixes its generated descriptors before the supplied custom
command line. Source Git blobs for this logic and transport endpoints match
native04, native05 and current root exactly. Transport version is 2; device
IDs are standard block=2, GPU=16, input=18.

| Device | Command-line descriptor | IRQ |
| --- | --- | ---: |
| Root disk | `virtio_mmio.device=512@0xf0000000:5` | 5 |
| GPU | `virtio_mmio.device=512@0xf0003000:9` | 9 |
| Input 0 | `virtio_mmio.device=4K@0xf0004000:10` | 10 |
| Input 1 | `virtio_mmio.device=4K@0xf0005000:11` | 11 |

The x86 boot-parameter page is zero initialized; no ACPI RSDP, DT or PCI
enumeration table is supplied. Command-line MMIO registration is the intended
standard discovery path. Optional setup_data entropy is unrelated to devices.

The retained physical S32 serial contains those exact descriptors, followed
by `PCI: Fatal: No config space access function found`, and then registration
of all five MMIO platform devices (including network) at guest 73.17–73.38s.
That is direct evidence that the PCI diagnostic did not prevent registration.
It is prior S32 evidence, not a claim about current S33 binding or mounting.

Compact receipts: `source-summary.json` (kernel/config/package binding,
transport source blobs, root module metadata and selected S32 serial) and
`remote-summary.json` (fresh initrd inventory/hash, UUID, udev records and VM
evidence hashes). No new PCI implementation or guest alteration is justified
by this audit. Next acceptance remains the actual S33 vda/root/DRM/input logs.
