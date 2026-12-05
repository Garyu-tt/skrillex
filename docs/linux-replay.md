# Direct Linux entry experiment

`make build/linux-replay` builds a bounded host runner for relocatable x86-64 bzImage files. Example: `build/linux-replay /path/to/bzImage /path/to/initramfs 512 1000000000 reference >serial.log`. Use `native` only on an AArch64 host with native execution support. The command reports the actual stop on stderr; exit 3 is a bounded execution stop, never boot success. Exit 2 rejects invalid input. The harness uses a fixed low reserved range, identity-mapped long mode, one CPU, a minimal polled COM1 and delay port, no disk, no EFI, and no additional fabricated port responses. This is a fresh boot, not the original external WSL checkpoint. A standalone real kernel and initrd must be supplied separately; only the synthetic entry fixture is part of CI. An exact `SKRILLEX_INIT_OK` line from the synthetic guest `/init` ELF is required to demonstrate the minimal real Linux /init milestone. The generator (`tools/linux/make_smoke_initramfs.py`) emits an ELF which writes the marker to stdout with the Linux syscall ABI and then pauses; the marker is not a kernel printk or the host's diagnostic summary.

The runner resumes partial REP operations without charging unretired elements as retired instructions. The global instruction budget, an independent cap of 262,144 runner calls and a 64-transition cap bound the experiment. A synthetic regression spans three 1024-element yields and verifies both completion and exact four-instruction budget exhaustion. The real Ubuntu 6.8.0-151 run at 53636bb stopped after 1453 instructions at RIP 0x010002aa with budget exhausted; that was a frontend yield, not a demonstrated unsupported opcode. Subsequent runs record the actual next boundary.

The second real Ubuntu diagnostic (47407744501) reached 334506 retired instructions at RIP 0x05016c0c, then unsupported guest instruction (first byte 49). The exact instruction is not yet identified. The runner now prints up to 15 guest instruction bytes using the final MMU configuration and RAM-only probes on this stop, and permits all 64 documented canonical-half transitions. The REP fixture checks all 3073 output bytes rather than only the last.

## Real-kernel replay progress

Ubuntu linux-image-6.8.0-151-generic (6.8.0-151.151), 512 MiB, reference execution: run 47413878469 stopped after 27,218,944 instructions at SHR BX,4. Run 47414208029 on f7804d1 completed its 100,000,000-instruction budget at RIP 0x0501266a, with no /init marker. The subsequent diagnostic used a 1,000,000,000-instruction budget with a 900-second timeout; the current PCI diagnostic uses 1,500,000,000 instructions with a 1,500-second timeout and a 100,000,000-instruction fallback. The workflow records the actual package version, input hashes and stop evidence; this is not a boot-success gate. The ISA overlay remains partial and cites the specific tests for ADC and SHR rather than claiming complete instruction families.

The direct replay platform now models an empty PCI configuration mechanism #1 bus (CF8 address latch and CFC–CFF data window). With CF8 bit 31 set, absent functions read as all ones and writes have no effect. With bit 31 clear, accesses to the data window remain unmapped and fault, as do unrelated ports. No PCI devices, PCI routing, or host port access are provided. Run 47418710387 reached 995,550,791 retired instructions and stopped on an OUT to CF8 in the higher-half kernel; the next diagnostic uses a 1.5-billion-instruction budget.

### Exact timestamp-counter checkpoint

The [Ubuntu job for 9b3b1f42](https://github.com/Garyu-tt/skrillex/actions/runs/47452873148/job/145458864813) used the pinned Ubuntu 6.8.0-151.151 kernel and retired 1,030,881,055 guest instructions. It stopped before executing RDTSC (0F 31) at guest RIP ffffffff81b60302. The init marker was not observed. A green diagnostic job means the bounded run and evidence collection completed, not that Linux booted. This is the direct kernel route; it is not a result for signed GRUB, Arch, or physical Switch hardware.

The System runner now exposes a deterministic virtual RDTSC: one tick per retired guest instruction, carried between runner calls. It neither reads the host clock nor advertises a calibrated or invariant TSC. CR4.TSD rejects user-mode reads without retirement or register changes. Synthetic tests exercise the low-half rollover, preserved flags and split-budget equivalence. The real-kernel replay remains a separate diagnostic and must still observe the init marker before calling this a boot.

### Exact i8254 checkpoint

The [Ubuntu run on 4072a632](https://github.com/Garyu-tt/skrillex/actions/runs/47469681471/job/145514966383)
passed the AND and ADD boundaries and reached 1,295,618,948 retired
guest instructions. It stopped on guest port I/O at RIP ffffffff821f2d51
on an OUT to port 0x43. The last serial text identifies the i8254 probe;
the init marker was not observed. The final serial fragment is literally
`Poking KASLR using i8254` (without a trailing newline in the job output,
so the host summary `LINUX_INIT_MARKER=not_observed` follows on the same
line). Preserve both observations alongside the `nokaslr` command line;
the fragment alone does not establish the call path or entropy quality.
This is a device boundary, not an unsupported ALU instruction or a
signed-GRUB/Arch result.

[Upstream Linux v6.8](https://github.com/torvalds/linux/blob/v6.8/arch/x86/lib/kaslr.c#L25-L79)
uses a PIT status/counter readback as a fallback in early KASLR. That is
background, not the demonstrated origin of the observed port access:
the exact Ubuntu job's serial log reports `KASLR disabled: 'nokaslr' on
cmdline.` and records the command line:

```text
console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init
```

The checkpoint therefore demonstrates only the device boundary in the
existing no-KASLR diagnostic profile; it is not evidence of a KASLR-enabled
boot or of entropy availability. The current replay platform does not
implement a PIT, and its deterministic instruction-count timestamp is not
a source of entropy. A future device implementation must keep timer
functionality distinct from entropy claims and avoid forwarding guest port
accesses to the host. Acceptance of a KASLR-enabled path requires a separate
run without `nokaslr`, with the actual boot and entropy evidence; do not
treat a deterministic stub or this diagnostic as that acceptance.

The checkpoint is tied to source commit
`4072a632b1e109c8c92f534438a3c0b5069ca601`, Ubuntu package
`linux-image-6.8.0-151-generic` version `6.8.0-151.151`, 512 MiB,
reference execution, a 1,500,000,000-instruction budget and a 1,500-second
host timeout. The recorded exit was 3, not a timeout. The job's SHA-256
values identify the actual inputs:

| Input | SHA-256 |
| --- | --- |
| Downloaded `.deb` | `0100b9df02a44fd4038bf4f0b98e3f8699bfb6c398d8eeac3c607af34f96a2f8` |
| `bzImage` | `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be` |
| `initramfs.gz` | `b16de6eb52651e62bd363383c1e5f6d7bc33f9386ee83050fe31d886b6eec85d` |

The workflow resolves the current archive candidate and then downloads
that exact package version; it does not freeze the version across runs.
Compare the recorded input hashes and execution profile before treating a
later stop as progress on the same kernel. A short fallback run after a
host timeout is distinct evidence, not a continuation of the long run.
