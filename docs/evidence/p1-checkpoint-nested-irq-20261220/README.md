# Cold CPU restore inside nested guest interrupts

The earlier [synthetic checkpoint](../p1-synthetic-checkpoint-20261220/) preserved a pending RX byte and STI shadow. The [shared PIC probe](../p1-shared-pic-restore-20261220/) drove acceptance and EOI from C. Here a synthetic x86-64 guest itself handles two interrupts, acknowledges the PIC and returns through two live stack frames. The host runner stays unchanged.

## Reproduce

On Linux AMD64, set `SKR` to an absolute path to the read-only Skrillex tree. From this directory run the reference, undefined-behavior sanitizer and hosted Cortex-A57 tests serially. CPU 0 can be replaced by one permitted CPU. Use an executable, writable temporary directory.

```sh
for flag in '' --ubsan --qemu; do
    nice -n 19 taskset -c 0 python3 -B run.py --root "$SKR" $flag || exit 1
done
```

The script checks the earlier builder by SHA-256, imports its C11 compilation routine and requires the recorded dependency digest. The A57 test additionally needs `aarch64-linux-gnu-gcc`, static runtime support and `qemu-aarch64`. The C fixture imports the earlier C helpers, renaming its entry point. Every invocation of the resulting binary uses a fresh process. Images pass through pipes only. [results.txt](results.txt) records the source digests, compared image digests, controls and observed arena synchronization counts.

## Interrupt path

The guest executes LIDT, remaps the master PIC and enables IRQ0 and IRQ4. One simulated RX byte asserts IRQ4. Inside the IRQ4 handler the guest programs a one-shot PIT for one tick, waits eight NOPs and performs a synchronous delay-port OUT so the replay clock advances before STI. IRQ0 now outranks IRQ4. Instructions protected by the two STI shadows set the address and value for the timer handler's store of `0x12345678` at `0x20000`. The handler emits B. Each handler issues its own EOI and IRETQ. The outer handler consumes and echoes C exactly once. The main routine supplies A and D, then executes CLI and HLT. All I/O uses modeled devices and a four-byte in-memory sink.

| Retired | Master IRR/ISR in hex | Preserved state |
|---:|:---:|---|
| 22 | 10/00 | IRQ4 pending under STI shadow |
| 37 | 01/10 | UART line held high, IRQ0 edge pending under second STI shadow |
| 38 | 01/10 | Shadow expired, IRQ0 eligible before CLI |
| 41 | 00/11 | Both handlers active, RAM marker and B committed |
| 43 | 00/10 | Inner EOI completed, both frames still live |
| 46 | 00/10 | Inner return complete, RX consumed, C in AL awaiting output |
| 49 | 00/00 | Outer EOI completed, outer return still pending |

Each paused image equals the stock `replay_execute` prefix at its retirement limit. Each resumed result equals the 2,098,388-byte continuous image through retirement 54 except offset 56. This byte measures consumed runner calls, 1 continuous, 2 with one restore, 4 for the repeated sequence 22 → 37 → 41 → 54. The full RAM, CPU, modeled peripherals, phase and transcript match. The test checks both saved return frames, the per-process output count, exactly two accepted interrupts, one PIT expiration and zero final IRR/ISR. Every A57 restore must publish fresh generated code in the hosted fixed-cache arena.

Only seven exact one-call prefixes and two exact chained prefixes are accepted. Thirteen invalid images and two out-of-order continuations must fail before execution, with zero A57 code publications. The 168 field checks per backend deliberately alter and restore individual decoded fields across ten valid imports, testing semantic rejection separately from the outer digest gate.

This is a low-half 2 MiB CPU witness with deterministic instruction time and synchronous modeled ports. Both paths share the emulator. It provides no production import API or independent ISA oracle. VirtIO transports, host clocks, external input, physical devices, persistent media, GPU state and OS resumption remain outside this test.
