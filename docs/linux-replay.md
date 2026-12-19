# Direct Linux bzImage host replay

This is a bounded host diagnostic, not GRUB, physical hardware, an EFI
firmware path, an Ubuntu installer, or evidence that Linux booted. It accepts
local files only and enters a relocatable x86-64 bzImage in identity-mapped
long mode with an optional initrd. There is no disk or network device, no
download path, and no dependency on host Wi-Fi or guest credentials.

Run the host synthetic contract with `make check-linux-replay`. Run the same
contract through the statically linked AArch64 binary and user-mode QEMU with
`make check-linux-replay-aarch64`. The checks cover the boot-parameter page,
initrd placement, serial output, PIC/PIT transactions, bounded execution, HLT
reporting, the empty PCI bus, and fail-closed port handling. They do not prove
that a Linux kernel reached `/init`.

For an explicit local run, use:

```text
build/linux-replay bzImage initrd-or-- RAM-MiB instruction-budget reference|native
```

Every terminal guest stop returns status 3 and writes the stop reason, RIP,
retired count, runner-call count, and selected diagnostic state to standard
error. This status is diagnostic; it is never a boot-success result.

## Pinned Ubuntu witness inputs

The exact package used for the preserved late `/init` witness is the official
Ubuntu package
`linux-image-6.8.0-151-generic_6.8.0-151.151_amd64.deb`, available from:

```text
https://archive.ubuntu.com/ubuntu/pool/main/l/linux-signed/linux-image-6.8.0-151-generic_6.8.0-151.151_amd64.deb
```

Place that package, its extracted kernel named `bzImage`, and the preserved
test input named `initramfs.gz` in one directory, then verify all three before
a replay:

```text
inputs=/absolute/input/directory
dpkg-deb -x \
  "$inputs/linux-image-6.8.0-151-generic_6.8.0-151.151_amd64.deb" \
  "$inputs/package-root"
cp "$inputs/package-root/boot/vmlinuz-6.8.0-151-generic" "$inputs/bzImage"
python3 -B tools/linux/make_smoke_initramfs.py "$inputs/initramfs.gz"
```

The pinned initramfs gzip stream is generated in a Linux environment; the
digest gate catches host gzip-header or compression differences.

```text
make check-linux-replay-inputs LINUX_REPLAY_INPUTS_DIR="$inputs"
```

The target checks `docs/linux-replay-inputs.sha256` and performs no download.
The package and extracted kernel are official Ubuntu artifacts. The initramfs
is a generated Skrillex witness input, not an Ubuntu installer or official ISO.
A matching digest establishes input identity only; it is not execution or
installation evidence.

## Current execution boundary

This first production-path port intentionally preserves the historical safety
bounds: at most 2,000,000,000 retired instructions and 262,144 runner calls.
The saved near-exec witness reports about 3,101,022,432 retired instructions,
so this runner cannot by itself reach that saved depth. Raising the bounds and
qualifying a long cold replay is separate work after the first deterministic
cold stop is recorded on both host architectures.

The replay bus connects caller-owned PIC and PIT models. The PIT advances by
committed virtual CPU ticks at bounded execution-slice boundaries; this is not
cycle-accurate timing. HLT is reported as a stop rather than fast-forwarded.
COM1 uses the historical replay console, not the separate buffered UART model.

The runner and synthetic test are selectively ported from
`e6b812c35a11963d232161d454381b31c3172fc8`. They use the current production
core; no historical branch or saved diagnostic runtime is merged here.
