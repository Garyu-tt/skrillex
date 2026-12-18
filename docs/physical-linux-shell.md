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

## Current physical continuation: sample 14

The physical ARM64 Linux host now runs Skrillex's native backend. The separate
minimal Linux 6.12.117 guest has reached `/init` interpreter entry with the
unchanged shell initramfs. After the reviewed byte/word, APIC-base, NEG and CALL
fixes, sample 13 stopped at a userspace BSS store with a page fault. The
diagnostic-only sample 14 reproduced the same stop and captured CPL3 with an
incorrectly retained active-PF latch. Linux's valid entry-to-task-stack frame
copy explains why an exact-stack-address return check was insufficient.
The next runtime clears that latch after a successfully validated IRET to CPL3;
same-CPL returns keep the original frame check. Targeted regression passes,
including a new PF on the still-denied access, but a physical run of this fix
and an interactive guest shell are still pending. See the
[sample 14 evidence and narrow fix](evidence/p0-physical-linux-shell-20261217/relocated-pf-return/README.md).
The full Ubuntu input remains a separate compatibility target. Physical hosted
execution does not qualify the independent bare-metal owner/handoff contract.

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
bare-metal receiver or a guest disk installation. A first 32K instruction
sample uses the unchanged current366 runner; its receipt must identify whether
the original marker-only input or the separately prepared shell input was used.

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

## RAM-only ARM64 Linux host image

`make_ram_host_initramfs.py` is a separate host-image packager. It embeds a
supplied static AArch64 BusyBox and static AArch64 `ld16-fixed-replay`, the
pinned x86 bzImage, and the chosen guest initramfs. The guest input may be the
original marker image or the separate shell image; its actual hash is recorded.
It also requires the two exact XUSB firmware files recovered from the existing
Linux 4.9 stock initramfs. It does not reuse that stock `/init`, which performs
disk/rootfs operations outside this RAM-only scope.

```sh
python3 -B tools/linux/make_ram_host_initramfs.py \
  --busybox /verified/static-arm64-busybox \
  --replay /verified/static-arm64-ld16-fixed-replay \
  --guest-kernel /verified/x86-bzImage \
  --guest-initramfs /verified/guest-initramfs.gz \
  --firmware-dir /verified/recovered-firmware \
  /existing/output-parent/new-ram-host
python3 -B tests/test_ram_host_initramfs.py -v
```

All inputs and the local scripts are checked before the fresh output directory
is created. The output contains raw `initramfs-host.cpio.gz`, its legacy U-Boot
wrapper `initramfs`, and `manifest.json`. The recovered `boot.scr` expects the
**wrapped** file: Linux OS 5, AArch64 architecture 22, RAMDISK type 3, gzip
compression 1, timestamp/load/entry zero and valid header/payload CRC32. The
manifest binds both outputs, the newc archive, every input and the host scripts.
Compression versions are recorded; equal toolchains and inputs produce equal
bytes. These are packaging checks, not execution evidence.

The host retains `/init` as PID 1 on RAM storage. It mounts proc, sysfs,
devtmpfs and configfs, records host uname/device-tree/boot-ID/cmdline/uptime and
verifies the embedded input hashes. Its only automatic guest run uses 1536 MiB,
32768 retirements, native Profile16, 64 maximum calls and progress every 8192
instructions. BusyBox `timeout -s TERM -k 5 30` bounds this child. Guest stdin is
`/dev/null`; no disk is attached. Guest serial stdout and runner stderr remain
separate under `/run/p0`, alongside raw exit status and start/end uptime.
BusyBox preserves a raw program/signal status, not GNU timeout's status 124.
Status 3 is a diagnostic result, not a successful guest-shell verdict.

USB uses the recovered L4T ACM shape: known UDC `700d0000.xudc`, VID/PID
`0955:7020`, one `c.2` configuration and `acm.GS0`. Manufacturer/product strings
identify Exoboot P0. The bounded setup refuses an existing bound gadget and
never unbinds another owner. A background getty supervisor opens `ttyGS0` and
reopens the recovery session after exit. Blocking USB opens cannot stall PID 1
or the sample. Its prompt is **`HOST-ARM64-p0# `**, explicitly distinct from a
Skrillex guest shell. PID 1 survives all sample exit statuses and remains idle;
the guest sample is never automatically repeated. No SD mount, rootfs switch,
filesystem repair, resize, reboot, power or suspend operation is included.

The recovered host kernel, DTB, bootloader configuration and this image still
need a separately reviewed physical launch. Format validation does not promise
that the host kernel or BusyBox runs successfully, or that the x86 guest reaches
`/init`. Preserve the working slot A, common IPL, recovery and immutable marker
input during that launch. Actual host/guest execution must have its own receipt.
