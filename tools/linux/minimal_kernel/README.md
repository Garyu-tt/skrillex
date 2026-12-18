# Minimal Linux 6.12.117 serial guest

This is a genuine Linux kernel candidate for the physical Switch P0 shell
attempt. It reduces the compressed kernel and guest RAM work while retaining
the existing Skrillex CPU and device implementation. It is separate from the
unchanged Ubuntu 6.8.0-151 image; results with this kernel do not establish
Ubuntu compatibility.

`linux-6.12.117-serial.config` is the **resolved configuration**, SHA-256
`2950548ec391eadca3bfcc1cb25df50b94761264289ed6203427626b63b5bc81`.
It targets unmodified Debian Linux source 6.12.117-1, packaged as
`linux-source-6.12_6.12.117-1_all.deb`. The package was checked through the
already verified Debian trixie InRelease/Packages chain. Its SHA-256 is
`9141325315c7f1eca682113d185a8c77c82814aa6e32f7e127e61d6106403835`;
the extracted `linux-source-6.12.tar.xz` has SHA-256
`3b8ee8eaec6ff5e1661343ff73ac04ce59d020f552f29543c02f571960d75345`.

## Configuration and device contract

The kernel is x86-64, relocatable and compressed with LZ4. Its external initrd
support accepts gzip. ELF and script interpreters are enabled because the
separate shell archive contains a static x86-64 BusyBox and a `#!/bin/sh`
`/init`. COM1/8250, its console and early printk, TTY, proc, sysfs, tmpfs,
devtmpfs, futexes, normal users and POSIX timers are enabled. The archive owns
its console/ttyS0/tty/null nodes; automatic devtmpfs mounting is disabled.

SMP, tickless/high-resolution timers, PCI, ACPI, EFI, modules, networking,
block devices, compatibility ABIs, keyboard/mouse input, the independent
serio/i8042 bus and virtual/video consoles are disabled. The kernel uses the
periodic 100 Hz tick. The unrelated `SERIO` Kconfig defaults to enabled even
when `INPUT=n`, so both must be disabled for this serial guest.

Upstream x86-64 still forces **HPET_TIMER, X86_LOCAL_APIC and X86_IO_APIC** to
`y`. The archived request fragment's HPET request does not override this
Kconfig rule. The resolved config is authoritative. Use the supported runtime
parameters below; no kernel CPU checks, feature masks or driver source were
patched. The independent review compared eight critical boot/CPU/Kconfig
files byte-for-byte against the authenticated source archive.

The existing diagnostic replay targets provide partial x87/XMM support.
Linux x86-64 and this BusyBox/libc retain their normal baseline ISA
assumptions. Configuration and ELF validation do not prove that the emulated
CPU implements every instruction used during boot or an interactive session.
An actual guest failure must identify any next implementation change.

## First delivered artifact

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| bzImage | 1,168,384 | `5e43f34f7364836e86267b5510000188c989d9117b08acf325db2f5ac85e7db7` |
| vmlinux | 10,319,968 | `7aa8ea8008c66211b06e9ce4db5b6a105974ee8c6a381efe0794005c5c199a06` |
| System.map | 578,848 | `410a83b3993ccf05196bba137b98ea15bd3af760f8656f16e420d99ee84b3f1f` |

The complete source, original source package, tools, build outputs, compressed
kernel symbols and logs are retained under the task directory on Yoda:

`/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p0-tiny-linux-6.12.117`

The delivered outputs are under `build-1/`; the kernel is
`build-1/arch/x86/boot/bzImage`. Preserve `vmlinux`, `System.map` and `.config`
for exact fault attribution. Earlier configuration candidates are retained
separately as `initial-candidate/` and `serial-intermediate/`; their hashes
must not be substituted for the final artifact.

The actual Skrillex `skr_linux_bzimage_inspect_header` and
`skr_linux_bzimage_build_zero_page_options` functions accepted the final header
on the build host. No guest instruction was executed during this check. For
128 MiB of legacy RAM and the existing 1,063,719-byte shell initrd, the kernel
loads at `0x01000000`, its direct 64-bit entry is `0x01000200`, its initialization
extent is 10,104,832 bytes and the initrd begins at 133,152,768. The initialization
extent and initrd do not overlap. The boot protocol is 2.15, kernel alignment
is 2 MiB and the command-line limit is 2,047 bytes.

Use this 120-byte command line with the existing supported `--cmdline=` option:

```text
console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable
```

The intended first run uses legacy **128 MiB**, with `--profile16` omitted,
and the unchanged replay CPU implementation. This also selects the documented
legacy layout and one-tick-per-instruction clock instead of Profile16's eight.
The 64 canonical-domain-transition limit remains enabled. Instruction and call
budgets, external deadlines and the separately reviewed FIFO input handling
remain required. No disk is attached. Record any reached bound as its actual
stop reason; it is not permission to remove the bound in advance.

## Build provenance and reproduction

Small receipts, the package metadata, exact task recipes, license notices and
header validator are in
`docs/evidence/p0-physical-linux-shell-20261217/minimal-kernel/`.
`source-provenance.json` binds the source package and task-local dependencies;
`configure-final.json` binds the resolved configuration, tool bytes and build
environment. `tool-versions-and-license.json` records actual tool versions.
`build-final.json` identifies the delivered artifact. The archived scripts
are the task's actual recipes and retain their original absolute dependency
paths; they are evidence, not a system package installer.

The kernel was built using the existing GCC 14.2.0 toolchain/sysroot, with
task-local authenticated make 4.4.1, bison, flex, bc and LZ4 dependencies. No
system packages were installed. Builds use `ARCH=x86_64`, a separate `O=`
directory, `-j2`, an empty external `INITRAMFS_SOURCE` and the `bzImage` target.
The source directory is unchanged. The environment fixes locale/timezone,
`SOURCE_DATE_EPOCH=0`, Kbuild user/host/version and the epoch build timestamp.
Compiler file-prefix maps normalize source and output directory names.

For a fresh build with these same tools, copy the resolved config to a new
output directory, run `olddefconfig`, require the same config SHA-256, then
run `bzImage` using the recorded make arguments and environment. The separate
`recipe/build-clean-2.py` records this operation without altering the delivered
candidate. A reproduction result is valid only when its receipt explicitly
compares the output hashes; fixed settings alone are not proof of equal bytes.

The recorded clean build in `build-clean-2/` completed successfully in 179.64
seconds. `build-clean-2.json` confirms that bzImage, vmlinux, System.map, the
resolved config and generated `compile.h` all match the delivered candidate
byte-for-byte. The delivered candidate was produced by the initial build plus
the reviewed configuration reductions; the comparison build started with an
empty, separate output directory. Neither operation executed the guest.

This directory records source preparation and build/format evidence. Physical
host identity, guest progress, serial output and command/response acceptance
belong to the separate physical-attempt receipts. The working A slot, common
IPL, Ubuntu image and original 209-byte marker input are outside this build.
