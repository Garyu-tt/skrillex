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
build/linux-replay bzImage initrd-or-- RAM-MiB instruction-budget reference|native \
  [--max-calls=N] [--progress=N]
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

## Long-cold execution boundary

By default, the runner accepts at most 3,200,000,000 retired instructions and 440,000
runner calls, with at most 8,192 instructions requested from the core per
call. These paired bounds cover the saved near-exec witness depth of
3,101,022,432 retired instructions and 388,163 calls. They do not establish
that a fresh replay reaches that depth or the same terminal state.

The production loop uses the same checked 64-bit accounting helper exercised
by the host and static AArch64 regressions. It refuses a core result larger
than the requested slice or remaining budget without advancing the reported
retired count. The call-capacity relationship is a compile-time invariant.

Two optional arguments support bounded long-run observation without changing
existing invocations:

```text
--max-calls=N   lower the 440000 call ceiling for a diagnostic run
--progress=N    report after at least N additional retired instructions
```

`--max-calls` cannot raise the compiled ceiling, and the progress interval may
not exceed the requested run budget. Progress is driven only by committed
instruction counts, never wall time, and leaves guest serial stdout unchanged.
A call limit, an accounting fault, budget exhaustion, HLT, or any other stop
remains diagnostic exit status 3 rather than boot success.

For an explicitly supervised original-distribution cold boot,
`--extended-boot-budget` selects a separate finite ceiling of 8,000,000,000
retired instructions and 1,100,000 calls. The positional instruction budget is
still required and may be smaller; an explicit `--max-calls` may lower this
mode's ceiling. Without the flag, the original limits and rejection behavior
remain unchanged. The separate `ld16-host-measure` target rejects this option.
The runner logs both selected ceilings and requested bounds before execution.
Use a separately bounded process supervisor when testing on hardware.

The motivation is the preserved 2026-12-18 cold run of the original Ubuntu
6.8.0-151 kernel: it consumed exactly the former 3.2-billion limit during
page-table permission auditing after init-memory release, before `/init`.
That incomplete run and its guest watchdog warning remain failure evidence;
selecting the larger bound does not suppress guest checks, change guest bytes,
alter virtual time, or turn a runner stop into an acceptance result. The
accepted S27 binary and its existing launch recipes retain their original
bounds. Checked 64-bit accounting and the 8192-instruction maximum slice apply
equally in both modes, including across the 32-bit counter boundary.

On HLT at either ceiling, replay checks the normal interrupt wake conditions
without advancing the devices, TSC or idle counters. If an IRQ is already
eligible or the scheduled device deadlines would wake the CPU, the runner
reports budget exhaustion. The architectural HLT and the raw instruction
result are preserved. If no interrupt could wake it, HLT is still reported.
Earlier logs that stopped on HLT exactly at a ceiling cannot distinguish
these outcomes from the stop line alone. Verify serial evidence separately.

The PIT, RTC and COM1 use the same 1,193,182 Hz clock. The original replay
model advances one device tick per retired instruction. Profile16 defines
eight TSC cycles per device tick, with one CPU cycle per retirement from
reset. This reuses the factor from the #1523 experiment uniformly for all
code and privilege levels. The fractional phase persists over I/O and
runner boundaries independently of writes to IA32_TSC. The model is
deterministic and makes no claim about host speed.

With one cycle per device tick, IRQ0 at a reload of 1193 can starve
ordinary execution when the ISR itself takes longer than 1193 instructions.
The Profile16 clock allows 9544 instructions per period. The IRQ regression
programs both PICs, installs an IDT entry, and exercises IRETQ after two
different handler lengths. Interrupt masks and priority remain guest-owned.
Before each IN or OUT, the bus applies only time already elapsed. The end of
each slice charges the remainder. With no port traffic a timer IRQ can still
be delayed until the end of the slice. HLT idle counters count device ticks.
Advancing to an eligible deadline credits only the remaining CPU cycles to
TSC and consumes the fractional phase. A pending IRQ costs no idle time.
HLT may advance idle time to an eligible PIC interrupt within the remaining
runner limits. Idle ticks do not consume retirement budget.

For [8254 mode 4](https://www.scs.stanford.edu/20wi-cs140/pintos/specs/8254.pdf#page=15)
the deadline is the rising edge at the end of a software-triggered strobe.
With GATE high, one clock loads the completed write, N more bring OUT low,
and the next clock restores OUT and raises IRQ0 on channel 0. The count
wraps without generating a second pulse. Channel 2 uses the same counter
with the speaker gate and no IRQ. Read-back distinguishes the pending
load, active count and low pulse. A new completed write can retrigger
the counter without another mode command.

The runner and original synthetic test were selectively ported from
`e6b812c35a11963d232161d454381b31c3172fc8`. They use the current production
core; no historical branch or saved diagnostic runtime is merged here.
