# One Linux runtime, two kernel checks

Ubuntu and Arch are guest inputs, not separate emulator implementations. Use
one exact Skrillex source revision and propagate generic fixes through the
shared AMD64 System decoder, runner and device models. Do not select CPU
instruction semantics by distro. An observed stop in either kernel can guide
a shared fix, but each guest should be replayed independently afterward.

## Comparable smoke runs

Use reviewed local kernel images, the same generated initramfs, RAM size,
instruction budget and serial command line. The image digests below identify
the inputs for this experiment; they do not establish authenticity.

| Guest | Kernel | SHA-256 of bzImage |
|---|---|---|
| Arch | 7.3.6.arch1-2 | `071e7c01602601f2b04af4a60fa180b103aedbba6e2c921089390b758f33e941` |
| Ubuntu | 6.8.0-151.151 | `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be` |

```sh
make build/linux-replay
python3 tools/linux/make_smoke_initramfs.py smoke-initramfs.gz
sha256sum "$ARCH_IMAGE" "$UBUNTU_IMAGE" smoke-initramfs.gz
build/linux-replay "$ARCH_IMAGE" smoke-initramfs.gz 256 8000000 reference --checkpoint > arch.serial 2> arch.stop
build/linux-replay "$UBUNTU_IMAGE" smoke-initramfs.gz 256 8000000 reference --checkpoint > ubuntu.serial 2> ubuntu.stop
```

These commands report bounded stops with exit 3, not success. For backend
parity, compare each guest's own stop, checkpoint and serial output against
its AArch64 native replay on the same revision and inputs. Checkpoint v2
also compares the guest PCI address latch; an empty bus has no devices. The two guests
need not retire the same number of instructions or produce identical digests.
A counter alone says nothing about how near the kernel is to entering userspace.
Require the actual `SKRILLEX_INIT_OK` serial line from the trusted smoke init
before counting `/init` as reached. Direct entry does not test GRUB, a disk
root, Secure Boot, or the physical Switch.

For a single bounded run that preserves the input digests, stop evidence and
optional backend comparison in a new directory:

```sh
python3 tools/linux/replay_matrix.py --runner build/linux-replay \
  --arch "$ARCH_IMAGE" --ubuntu "$UBUNTU_IMAGE" --initrd smoke-initramfs.gz \
  --output linux-matrix
```

Pass `--native-runner` (and optionally `--qemu qemu-aarch64`) for comparison
against a build of the same source revision. A zero status means diagnostic
collection and any requested comparison passed, not that either kernel
booted. See each guest's `init_marker` and stop in `report.json`. Use a fresh
directory and stable, trusted local input files for each run.

Use `--require-init` as a separate userspace gate. Regenerate the smoke
initramfs with the same Python interpreter; the gate refuses any different
archive. It fails unless the marker appears for both kernels and in every
requested backend, with backend parity if requested. A failed gate still
leaves `report.json` and the per-guest logs. This gate verifies a minimal
userspace entry, not a boot through GRUB or a real root filesystem.
