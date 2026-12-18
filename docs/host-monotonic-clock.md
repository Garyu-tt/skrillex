# Optional host-monotonic replay clock

The Linux replay accepts `--clock-host-monotonic` as an explicit opt-in.
Append it to an existing replay command; the default remains the deterministic
instruction clock. This is a future interactive-runtime candidate, with no
physical stock-boot or performance result yet.

`--rtc-host` remains independent: it seeds the CMOS date once. Neither that
option nor `--runtime-stats` selects the new guest clock.

## Time and accounting

One serialized `CLOCK_MONOTONIC` provider supplies elapsed nanoseconds. The
same samples drive guest TSC and the existing PIT, RTC and UART models:

| Replay profile | TSC frequency | Peripheral input frequency |
| --- | ---: | ---: |
| Original lab profile | 1,193,182 Hz | 1,193,182 Hz |
| LD16 (`--profile16`) | 9,545,456 Hz | 1,193,182 Hz |

Fractional cycles persist across samples. Guest `WRMSR IA32_TSC` changes a
modular TSC offset and cannot rewind peripheral time. Guest TSC wrap is
architectural; overflow in elapsed host time is an explicit runner failure.
The existing instruction budget still counts only actual retired guest
instructions, including restartable REP behavior. Runner calls remain
separately bounded. Host waiting does not manufacture either retirement or
deterministic idle ticks.

The provider is sampled on TSC access, before port I/O, at runner boundaries,
and at most 256 CPU interrupt-poll boundaries apart, including with IF clear.
It and all peripheral callbacks run on the CPU thread. No asynchronous timer
or additional execution layer is introduced.

## HLT and input

An interruptible HLT waits through `nanosleep`, with each requested sleep
capped at 10 ms and shortened to the next deliverable PIT/RTC/UART deadline.
The runner returns to its existing nonblocking service/input pump after
every wait. An interrupted sleep returns early to that pump. A pending IRQ
requires no wait, and masked earlier deadlines cannot hide an eligible later
IRQ. `CLI; HLT` remains terminal. At the call or instruction cap the runner
does not wait or advance time to invent a wakeup.

This bounds requested idle waits, not host scheduling latency. Host scheduling
may oversleep. While guest code runs, service polling keeps its existing
8,192-instruction slice; clock sampling has a work-count bound rather than a
hard wall-time bound. Under a slow CPU translator, host time can progress
faster than guest work, so deadlines and timeout behavior can differ from the
deterministic mode. No boot-speed or desktop-responsiveness improvement is
claimed without a controlled stock-guest comparison.

## Failures and validation

Clock read failure, invalid or overflowing timestamps, backward time, and
sleep failure stop with `host clock failure`. The replay records the reason
and wait counters. They do not inject a guest #GP or change CPUID claims.
Freestanding users can continue to omit the provider; the POSIX source exists
only in the hosted replay CLI. The host measurement-only target rejects this
option to preserve its existing measurement contract.

Run `make check-replay-host-clock` for fake-clock conversion/device controls,
real guest interrupt/HLT/UART execution, CLI opt-in and duplicate rejection,
bounded waiting and EINTR, and explicit clock failures. The original
`replay-service`, `x64-pit-hlt-wake`, `linux-replay-budget`,
`x64-system-cpuid` and runtime-statistics CLI controls cover the unchanged
default paths. Current qualification is local host reference execution;
native AArch64 and physical stock boot remain unverified for this option.
