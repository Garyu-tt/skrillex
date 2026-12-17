# P0 physical Linux shell continuation

The owner now authorizes the first supported physical Switch Linux x86-64
attempt and iteration toward an interactive shell. This supersedes the earlier
source-only task scope. Preserve working slot A, the shared IPL and recovery.
Record physical execution separately from PC, QEMU, image generation and the
unchanged late-checkpoint witness at `aa5d3d7`.

The source branch is `p0/physical-linux-shell-20261217`, based on
`366337e59c799df2ec7b2c2d0fc3b1fbcde3dc68`. Its initial change only packages
a new shell input. It does not change the core decoder, replay lifetime,
the 209-byte marker initramfs generator or any physical launch contract.

## Build a separate shell initramfs

Supply a static **x86-64** BusyBox with these applets:
`cat cttyhack echo ls mkdir mount printf pwd setsid sh sleep uname`.
The builder never executes the supplied binary. It checks ELF64 little-endian
x86-64, executable/static-PIE type, bounded program headers and load extent,
an executable file-backed entry, absence of PT_INTERP and absence of DT_NEEDED.
Malformed dynamic tables are refused. Input files are limited to 8 MiB and
the mapped ELF extent to 64 MiB.

```sh
python3 -B tools/linux/make_shell_initramfs.py \
  --busybox /path/to/verified-static-x86_64-busybox \
  /existing/output-parent/new-shell-input
python3 -B tests/test_shell_initramfs.py
```

The new output directory contains `initramfs-shell.cpio.gz` and `manifest.json`.
Existing output paths, including symlinks, are refused. Invalid input is rejected
before output creation; an interrupted write can leave a new partial directory,
which is not a successful build and must not be reused as a fresh output.

The newc archive has stable path order, inodes, modes, root ownership and zero
timestamps. The gzip stream has no original filename and a zero timestamp.
The manifest binds the supplied BusyBox bytes, each archive entry, uncompressed
archive, compressed image and generator to SHA-256. It also records Python and
zlib versions: reproduce compressed bytes with the same compression toolchain.
Host input names, file modes, timestamps and output location do not enter either
output. Keep the kernel and runner hashes alongside this manifest for an attempt.

`/init` retains PID 1, opens console stdin/stdout/stderr, mounts proc/sysfs and
waits for `setsid cttyhack /bin/sh -i`; it restarts the session after exit/EOF.
Device nodes include console (5:1), ttyS0 (4:64), tty (5:0) and null (1:3).
The archive uses its own nodes and does not mount devtmpfs over them. BusyBox and
applet links are under `/bin`; the shell starts in `/root` with a writable `/tmp`.
Mount failures are printed on the guest console.

**ELF validation does not verify applet availability or CPU compatibility.**
In particular, it does not establish SSE/SSE2 or full x87 support. A supplied
BusyBox/libc must avoid unsupported instructions, or a real guest fault must
drive the next decoder investigation. Image generation proves no guest or
physical execution. Tests use synthetic ELF fixtures and never execute BusyBox.

## First execution boundary

If the existing supported ARM64 Linux rescue host is available on the physical
Switch, the current static `build/aarch64/ld16-fixed-replay` can run there with
1536 MiB, `native --profile16` and an explicitly bounded instruction/call budget.
This is Skrillex executing on the physical host. It is not the independent
bare-metal receiver or a guest disk installation. The first 32K instruction
sample uses the unchanged current366 runner and original marker-only input.

For a later shell attempt, pair the pinned kernel with the separately generated
shell initramfs and use `--serial-stdin`. Wait for `skrillex-p0# ` before sending
a fresh challenge and commands such as `uname -m`, `echo` and `cat /proc/version`.
Save stdout, stderr, exit status, exact input hashes and physical-host identity.
The prompt alone is insufficient: preserve the command/response exchange.

The existing loop is bounded at 3.2 billion retirements/440,000 calls and can
terminate on HLT with no eligible device wake. A future host-input arrival does
not itself keep that terminal state alive. Any interactive wait/resume change
must follow actual physical evidence and preserve accounting, IRQ semantics,
cancellation and limits. Diagnostic exit status 3 is not a boot-success signal.

The QEMU virt BIN must not be installed in a Switch slot. The physical receiver
still requires an independent live ownership provider and qualified handoff;
its session has no COM1 RX transport. A host Linux run changes none of those
bare-metal requirements. No physical deployment is performed by this builder.
