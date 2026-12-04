# Direct Linux entry experiment

`make build/linux-replay` builds a bounded host runner for relocatable x86-64 bzImage files. Example: `build/linux-replay /path/to/bzImage /path/to/initramfs 512 1000000000 reference >serial.log`. Use `native` only on an AArch64 host with native execution support. The command reports the actual stop on stderr; exit 3 is a bounded execution stop, never boot success. Exit 2 rejects invalid input. The harness uses a fixed low reserved range, identity-mapped long mode, one CPU, a minimal polled COM1 and delay port, no disk, no EFI, and no additional fabricated port responses. This is a fresh boot, not the original external WSL checkpoint. A standalone real kernel and initrd must be supplied separately; only the synthetic entry fixture is part of CI. A kernel-generated `SKRILLEX_INIT_OK` line is required to demonstrate the minimal real Linux /init milestone.

The runner resumes partial REP operations without charging unretired elements as retired instructions. The global instruction budget, an independent cap of 262,144 runner calls and a 64-transition cap bound the experiment. A synthetic regression spans three 1024-element yields and verifies both completion and exact four-instruction budget exhaustion. The real Ubuntu 6.8.0-151 run at 53636bb stopped after 1453 instructions at RIP 0x010002aa with budget exhausted; that was a frontend yield, not a demonstrated unsupported opcode. Subsequent runs record the actual next boundary.

The second real Ubuntu diagnostic (47407744501) reached 334506 retired instructions at RIP 0x05016c0c, then unsupported guest instruction (first byte 49). The exact instruction is not yet identified. The runner now prints up to 15 guest instruction bytes using the final MMU configuration and RAM-only probes on this stop, and permits all 64 documented canonical-half transitions. The REP fixture checks all 3073 output bytes rather than only the last.

## Real-kernel replay progress

Ubuntu linux-image-6.8.0-151-generic (6.8.0-151.151), 512 MiB, reference execution: run 47413878469 stopped after 27,218,944 instructions at SHR BX,4. Run 47414208029 on f7804d1 completed its 100,000,000-instruction budget at RIP 0x0501266a, with no /init marker. The subsequent diagnostic used a 1,000,000,000-instruction budget with a 900-second timeout; the current PCI diagnostic uses 1,500,000,000 instructions with a 1,500-second timeout and a 100,000,000-instruction fallback. The workflow records the actual package version, input hashes and stop evidence; this is not a boot-success gate. The ISA overlay remains partial and cites the specific tests for ADC and SHR rather than claiming complete instruction families.

The direct replay platform now models an empty PCI configuration mechanism #1 bus (CF8 address latch and CFC–CFF data window). With CF8 bit 31 set, absent functions read as all ones and writes have no effect. With bit 31 clear, accesses to the data window remain unmapped and fault, as do unrelated ports. No PCI devices, PCI routing, or host port access are provided. Run 47418710387 reached 995,550,791 retired instructions and stopped on an OUT to CF8 in the higher-half kernel; the next diagnostic uses a 1.5-billion-instruction budget.

Append `--checkpoint` for one versioned diagnostic line on stderr with the selected architectural registers, LAPIC state, the guest PCI CF8 latch and a digest of the guest RAM. Compare it with the stop and guest serial reports using the same kernel, initrd, RAM and instruction budget. The checksum detects divergence in the tested replay; this is not a save state, integrity attestation, or boot result. The default CLI and its guest-only stdout are unchanged.

For a long standalone replay add `--progress-every=50000000` to report exact
retirement milestones with current RIP on stderr. Each milestone is flushed
before the next slice, so it remains visible if the host kills the replay.
Choose a positive interval no greater than the total budget (at most 2,000
milestones). The runner call count can increase; the total budget, guest serial
output, and meaning of the final stop or `/init` marker do not change. This is
a diagnostic, not a saved state or a proof of boot.
