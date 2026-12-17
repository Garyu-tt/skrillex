# Linux Direct 16 on Cortex-A57

This branch reuses the Profile15 Fixed128 emitter, per-session arena ownership
and A57 startup for the ABI2 guest. The test target is **QEMU virt only**.
There is no Tegra lease in this target. Its memory ranges conflict with the
Switch boot environment. Never install the raw image in a boot slot or use
an older Linux Direct command to load it.

## Execution paths

* `source/linux_direct16_boot.c` populates the guest boot parameters, page
  tables, command line and payloads through the existing scatter layout.
* `tools/linux/replay_system.c` owns the CPU loop, interrupt delivery,
  PIT/RTC time and serial I/O for both hosted replay and the native guest
  session. A session retains its translation cache across calls. Memory
  permissions and guest instruction bytes are still checked on reuse.
* Profile16 selects both canonical halves in the paged system runner.
  Build every translation unit of this variant with
  `SKR_X64_SYSTEM_CANONICAL_PAIR` because the opt-in field is part of the
  system configuration. Only a complete 2^47-byte half may opt in.
  Each fetch uses its full linear address and is clipped to the end of
  its own window. Noncanonical targets, missing pages and NX still fault.
  This removes an artificial exit at the 65th low/high transition.
  The original single-window contract, instruction budgets and call
  budgets remain in force for their respective callers.
* `tools/exoboot/linux_direct16_session.c` takes validated backing views.
  It clears all banks, populates them and runs guest code. A terminal HLT
  alone cannot establish a userspace witness. The runtime has no guest
  success string or ELF4 stopping condition.
* `tools/exoboot/linux_direct16_runtime.c` checks the selected platform
  contract, enters the A57 MMU path and publishes the ABI2 report and STOP.
  The lab reserves three 512 MiB banks, an 8 MiB native arena, 32 MiB for
  the kernel and 2 MiB for the initrd. This target accepts no storage lease.
  The diagnostics include partial x87 support. They do not declare a
  complete production FPU implementation.

## A57 receiver for an independently owned board session

`make BUILD_DIR=build/ld16-a57 check-linux-direct16-receiver` builds the
freestanding receiver, checks startup and the independent ABI2 vector,
then verifies that a final link without a platform owner fails. Its
`profile16-receiver/linux-direct16-a57-receiver.o` is an AArch64 relocatable
object for integration. It has no standalone image, slot or launch path.
The test deliberately supplies no replacement ownership function.

Before entering A57 startup, the loader must already own the runtime,
mailbox and stack. Startup clears its private state. The platform must
retain independent evidence outside those cleared areas. The synchronous
`skr_linux_direct16_platform_owns` provider defined by the board integration
must populate an A57-private `Ld16BoardLease` while the MMU is still off.
Its only argument is a zeroed destination. Return exactly 1 for a live
grant covering all reservations with conflicting access excluded through
STOP and CPU retirement. Keep staged bytes immutable. A mailbox copy,
a previous sample of idle DMA or an address map alone cannot do this.

Before installing translations the receiver checks the generation,
lease digest, both payload sizes, the complete reservations including
execute permissions and the ordered guest bases against the private
decoded request. It rejects absent digests and storage descriptors.
After MMU readback the same grant supplies two independent SHA-256
digests to `ld16_run_guest_verified`. The runner compares the actual
staged bytes before clearing guest banks. The lease digest in ABI2
retains its original meaning. The provider and DMA exclusion remain
board integration work.

### Independent allocation description on the host

`tools/exoboot/linux_direct16_lease_wire.h` decodes L16G v1 into a private
`Ld16BoardLease`. The caller supplies two consecutive immutable 1024-byte
snapshots and the generation and digest pinned independently for this
attempt. An exact match checks consistency only. It cannot prove freshness,
DMA exclusion or ownership. This reader has no mailbox argument, supplies
no board callback and does not change the ABI2 image or start path.

| Byte offset | Little-endian field or raw bytes |
| --- | --- |
| 0 | ASCII `L16G`, then three u32 values for version 1, length 1024 and span count 5 through 20 |
| 16 | u64 generation followed by 32 raw lease digest bytes |
| 56 | Two u64 payload lengths, kernel first |
| 72 | Two SHA-256 byte strings in the same order, followed by 24 zero bytes |
| 160 | Twenty 24-byte slots with u64 physical base, u64 reservation bytes, u32 executable and u32 zero |
| 640 | Sixteen u64 guest bases in bank order |
| 768 | 252 zero bytes |
| 1020 | u32 CRC32C over the preceding 1020 bytes |

Runtime and Fixed128 are executable. Staged kernel, initramfs and guest
banks follow in that order with execute disabled. Unused slots and guest
bases must be zero. The `ld16-completion --check-lease` host test reads
exactly 2048 bytes from stdin and compares the decoded result with the
independent sixteen-bank fixture, including both manifest digests. The
`ld16-lease-wire` regression uses an independent one-bank byte vector to
check unused slots, mixed generations and rejection without partial output.

## Physical addresses in the LD16 table builder

The table builder takes full, decoded ABI2 reservations. Fixed code,
the 8 MiB arena and the two staged assets stay below 4 GiB. Guest backing
retains all 64 address bits through the descriptor and projection steps.
The builder checks whole 2 MiB blocks for overlap, including the arena.
It rejects mappings beyond its 39-bit identity window or more than four
distinct 1 GiB windows. Sparse L1 indices reuse the fixed pool of L2 pages.
The mailbox keeps its non-cacheable, execute-never L3 mapping.

For the exclusive end of the highest mapping, the builder selects the
smallest supported [TCR_EL3.PS](https://support.arm.com/documentation/ddi0601/latest/AArch64-Registers/TCR-EL3--Translation-Control-Register--EL3-)
among 32, 36 and 40 bits, subject to MMFR0.PARange and the 4 KiB granule.
The runtime compares the register readback against that exact plan.
The virt launcher still rejects all layouts except its three low banks.
The offline table tests do not install translations on physical hardware.

The ABI test also accepts a single 4096-byte vector from an independent
producer. In separate source trees, build the Exoboot
`tests/exoboot_linux_direct16.c` executable as `$producer`, then run

```sh
make BUILD_DIR=build/ld16-a57 build/ld16-a57/ld16-abi-map
"$producer" --emit | build/ld16-a57/ld16-abi-map --compare
```

This compares every byte including unused slots, then decodes the page,
checks CRC failures and walks the high bank from 4 GiB to 5.5 GiB.
The fixture carries no board authorization.

## Short checks

Run under Linux with GCC, AArch64 cross GCC and binutils, Python 3.9 or
newer, qemu-aarch64 and qemu-system-aarch64. Use separate build directories
when changing compiler flags. Make does not track changed command lines.

The `linux-direct16-runtime` and `linux-direct16-receiver` Make targets
select AArch64 tools through `CROSS_CC`, `CROSS_NM`, `CROSS_OBJCOPY` and
`CROSS_READELF`. These are executable paths, including
paths containing spaces; host `CC` or `NM` overrides do not select the virt
image toolchain. The relocatable receiver uses only `CROSS_CC` and
`CROSS_NM`. When calling `build_linux_direct_runtime.sh` directly, use its
`CC`, `NM`, `OBJCOPY` and `READELF` environment variables instead.
`make check-linux-direct16-build-tools` checks this delegation without a
cross compiler: its recording compiler exits before producing any object
or image. This check is not a runtime build or an ownership qualification.

```sh
d=build/ld16-a57
make BUILD_DIR="$d" check-linux-direct16 check-linux-replay
make BUILD_DIR="$d" check-linux-direct16-session linux-direct16-runtime
make BUILD_DIR="$d" check-linux-direct16-cpu
make BUILD_DIR="$d" check-linux-direct16-windows
sh tests/check_x64_native_fixed_cache.sh
FIXED_CACHE_ASSOC=1 sh tests/check_x64_native_fixed_cache.sh
```

The hosted session uses real generated AArch64 instructions under qemu-user.
Its tiny synthetic guest checks a zero qword across two pages in the second
bank with DS BTS and LOCK BTR. It tests CF, then reads the actual command line
and initrd through the boot parameters, transmits `cI` and halts. Expect 13
retired instructions, one call and two bytes. No EL3 state or STOP is
synthesized by this test.

The window regression uses a supervisor alias to cross the boundary
192 times in one slice. It also checks the exact 134-instruction budget,
the canonical hole and an unmapped upper PML4 entry. A separate test
uses a ring-3 loop and a ring-0 handler for 128 SYSCALL/SYSRETQ pairs,
then checks a prohibited instruction fetch after setting NX.

The optional two-way variant is from the Profile15 experiment at
`ba6b7be1`. It uses the same arena and the same 128 slots in 64 sets.
Keep it separate from the default image and its evidence.

```sh
alt=build/ld16-assoc
make BUILD_DIR="$alt" CPPFLAGS="-Iinclude -DSKR_X64_FIXED_CACHE_2WAY=1" \
  check-linux-direct16-session linux-direct16-runtime "$alt/aarch64/ld16-fixed-replay"
```

### Bounded ABI2 test with the actual #1523 inputs

Set `producer` to the host Exoboot encoder from the interoperability
test above. Use the original kernel and diagnostic initramfs.

```sh
d=build/ld16-a57
make BUILD_DIR="$d" "$d/ld16-reference" "$d/aarch64/ld16-input-session"
python3 -B tests/linux_direct16_input_session.py "$d" "$producer" "$kernel" "$initrd"
```

The script checks the two SHA-256 values and the complete external
mailbox fixture. It also passes the two digests from
`docs/linux-replay-inputs.sha256` to the A57 test independently of the
input files and ABI2 mailbox. The verified entry checks the actual staged
bytes after layout validation and before clearing guest RAM. Its caller
must own the views and keep both inputs immutable through population.
The ABI2 lease digest retains its original meaning.

The Linux userspace test reserves private anonymous mappings at the fixture
addresses and refuses a different mapping. It flips one byte in its private
initramfs copy, makes the inputs and guest bank read-only, and checks for
rejection without changing the mailbox or entering the runner. It also tests
an incorrect expected kernel digest and a missing manifest. With the original
bytes restored and the input pages still protected, the session uses a single 1536 MiB bank
starting at 4 GiB, populates it and enters Fixed128. A link wrapper in
this test alone stops execution after 32768 instructions and records the
progress intervals. The comparison covers three progress records, the
final RIP, retirement, calls, opcode, memory address, port and RCX. It
also checks the copied initramfs against the original. The guest status
must indicate budget exhaustion. A terminal halt would fail this test.
The fixture has a synthetic lease digest. No EL3 startup, physical memory
grant, kernel completion or userspace result is inferred.

## System-mode observation

Use new evidence directories. The first command exercises the default
synthetic guest, the second takes an unmodified kernel and a separate
diagnostic initramfs. The expected line belongs to the external observer.

```sh
bin="$d/profile16-virt/linux-direct16-a57-virt.bin"
python3 -B tools/exoboot/test_profile16_virt.py "$bin" "$d/virt-short"
python3 -B tools/exoboot/test_profile16_virt.py "$bin" "$d/virt-kernel" \
  --kernel "$kernel" --initrd "$initrd" --expect-line SKRILLEX_INIT_OK --timeout 3600
```

On the tested QEMU 10.2.1 Cortex-A57 model, CurrentEL reads 12 but
CPUECTLR.SMPEN reads back clear. The runtime publishes state 259, MMU
status 3 and STOP with zero guest retirements. This is a failed run. Preserve
the guard. The hosted session cannot qualify the missing EL3 readback.

The first 128 mailbox words carry the report. Words 160 through 335 are
the immutable input. Words 336 through 367 carry telemetry, followed by
STOP at word 368. The circular COM1 tail begins at byte 0x600. The observer
checks input identity, report binding, the stack guard, serial CRC and the
terminal state. A wrapped fragment is never accepted as a complete line.
Use the full hosted log and independent archive verifier for #1523.

## Cold comparison with archived inputs

Use the original #1523 input SHAs. The small initramfs is a diagnostic
userspace witness. This pair does not install Ubuntu or exercise a disk.
No snapshot, resume or late timer override is used.

```sh
d=build/ld16-a57
make BUILD_DIR="$d" check-linux-direct16-cpu
"$d/ld16-reference" "$kernel" "$initrd" 1536 3200000000 reference \
  --profile16 --progress=25000000 >"$d/reference-serial.log" 2>"$d/reference-replay.log"
qemu-aarch64 -cpu cortex-a57 "$d/aarch64/ld16-fixed-replay" \
  "$kernel" "$initrd" 1536 3200000000 native --profile16 --progress=25000000 \
  >"$d/native-serial.log" 2>"$d/native-replay.log"
```

The dedicated reference and A57 binaries share the partial x87 diagnostic
flags. The generic `linux-replay` executable omits them by default. The
six-instruction probe observes the actual guest CPUID bit through COM1
before either long run. It does not test x87 arithmetic.

Save each runner exit status immediately. Exit 3 also covers unsupported
instructions. Check both the complete serial log with the handoff's
`verify_init_witness.py` and the exit status and stop line with
`tools/check_ubuntu_witness_terminal.sh` from that same handoff.
Compare progress using retired count, call count and RIP. A matching prefix
only proves that prefix. These 1536 MiB experiments are separate from the
original 512 MiB acceptance series and from physical Switch acceptance.

For a host trace that reaches the 3,200,000,000-instruction stop while
the guest is still making progress, a separate measurement target can
measure the remaining distance. Use `make BUILD_DIR="$d" check-linux-direct16-measure`
to build and test it. The resulting `ld16-host-measure` accepts only
reference mode with `--profile16`, no disks, media, serial input or custom
command line. Its maximum is 440,000 calls times 8,192 instructions per
call. Short slices can exhaust the call budget first. Its evidence carries
`host-measurement-only`. Keep its output separate from acceptance runs.
Neither target changes the firmware budgets or the standard replay ceiling.

A board run requires an authorized Profile16 receiver, an exclusive RAM
lease that excludes all live owners and DMA, matching input and mailbox
contracts, and a verified recovery path. A static map or a prior successful
slot write does not establish those conditions.

## Validating terminal evidence

Keep the matching ELF beside the raw image. The observer regenerates the
raw image with objcopy and obtains the address of the six table pages
from the ELF symbol table. The report must name this exact TTBR0.
The validator binds all 704 input bytes to the original request, checks
the projected layout and EL3 state, and verifies both copies of the stack
and terminal telemetry. It checks the CRC over the entire serial ring.
A valid halt alone cannot confirm execution of the init process.

The following compares a synthetic high-bank terminal page with an
independently compiled Exoboot validator. Set `EXO` to the Exoboot tree.

```sh
d=build/ld16-a57
make BUILD_DIR="$d" "$d/ld16-completion"
cc -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -I"$EXO/bdk" \
  "$EXO/tests/exoboot_linux_direct16_completion.c" -o "$d/check-terminal"
"$d/ld16-completion" --emit | "$d/check-terminal" --check
```

## Guest block transactions on a host

The optional `SKR_LINUX_DIRECT16_STORAGE` build connects the existing
VirtIO MMIO and PIC model to a synchronous sector service. It is confined
to the hosted test. The isolated virt image rejects storage reservations.
The service requires a fresh generation, distinct 64 KiB buffers inside
the decoded reservation, and RAW media. The second device is an optional
read-only ISO. An uncertain completion retires both devices until independent
transport recovery. See Exoboot's LD16 memory document for the wire format.

```sh
mkdir -p "$d"
cc -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -I"$EXO/bdk" \
  "$EXO/tests/exoboot_linux_direct16_storage_peer.c" -o "$d/storage-peer"
make BUILD_DIR="$d" LD16_STORAGE_PEER="$d/storage-peer" check-linux-direct16-storage
# Use an existing read-only ISO9660 image instead of the generated test fixture.
python3 -B tests/linux_direct16_storage.py --iso "$ISO" --peer "$d/storage-peer" \
  native qemu-aarch64 -cpu cortex-a57 "$d/aarch64/ld16-storage-peer"
```

The first synthetic AMD64 guest programs queues in the second RAM bank.
It reads 512 bytes at the ISO primary descriptor into the third bank,
writes RAW sector 5 and requests FLUSH. The independent test service uses
a private 4096-byte temporary file. It syncs, closes and reopens that file
read-only, detaches the ISO and checks the complete file. A fresh guest
returns the sector through COM1. No user-provided RAW is opened.
The second peer test passes `--segmented` before `native`. It requires
a sparse-capable /tmp and uses eight temporary 2 GiB files. The guest
checks capacity bits 31 through 24 and copies 2048 bytes starting at
LBA 8388607. This crosses the 4 GiB byte offset after 512 bytes.
The service syncs all parts and reopens them without the ISO. Sparse host
files cannot qualify a physical FAT32 card or its cache durability.

Omitting `LD16_STORAGE_PEER` still exercises the client regression and
hosted reference and Fixed128 replay paths with disposable files. A physical
storage session also needs a real owner, cache handoff, deadlines, DMA
retirement and qualified recovery.
