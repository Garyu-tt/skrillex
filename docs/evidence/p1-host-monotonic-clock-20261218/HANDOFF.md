# Optional host-monotonic replay clock — implementation lane

Base: Skrillex 23217fd3ddec56cf58b12a68263635b5a029f91d.
Branch: feat/replay-host-monotonic-20261218.
This is a future candidate only; active physical S33/native04 is untouched.

## Scope

Preserve the deterministic default and exact retired-instruction accounting.
Add an explicit optional CPU TSC provider, with provider-owned guest WRMSR
offset, and a coherent replay clock driving PIT/RTC/UART from monotonic host
nanoseconds. Host-mode interruptible HLT must wait rather than busy-loop or
advance virtual time beyond the host, with bounded service/input polling.

No guest changes, CPUID claims, installations, new hardware run or claimed
boot-speed improvement. Use a fake monotonic provider for focused controls.
Backward time, timestamp/conversion overflow and provider failure must stop
with an explicit host clock error without inventing retirement or guest #GP.

## Initial implementation plan

1. Optional TSC access and periodic clock synchronization in the system runner,
   retaining the existing state layout and deterministic branch.
2. Shared replay conversion/provider and bounded host HLT behavior.
3. Small hosted CLI option with CLOCK_MONOTONIC and bounded waiting.
4. Focused fake-clock CPU/device/HLT/error controls and unchanged-default gates.

## CPU provider checkpoint

Optional SkrX64TscClock read/write callbacks, bounded periodic reads and an
explicit SKR_X64_RUN_CLOCK_FAULT are implemented. CPU state layout is unchanged.
The provider owns the guest TSC offset; deterministic reads/writes retain their
old modulo-retirement semantics. A clock failure does not inject guest #GP.

The existing x64-system-cpuid target passed once with its unchanged default
TSC controls and new injected-provider controls for CPL0/CPL3 reads, WRMSR
offset/wrap, periodic synchronization without RDTSC, missing callback rejection,
and precise read/write failures. Host reference execution only at this stage.
Full logs: /workspace/scratch/2c4a84bc3181/skrillex-host-clock-build-cpu.log and
/workspace/scratch/2c4a84bc3181/skrillex-host-clock-cpu-test.log.

## Replay clock/device checkpoint

The optional provider now drives PIT, RTC and UART from one monotonic
nanosecond sample. LD16 retains the virtual 8:1 TSC-to-device ratio
(9,545,456 / 1,193,182 Hz); the original lab profile retains 1:1.
Fractional ticks persist across samples. Guest WRMSR affects only the TSC
offset, including architectural unsigned wrap, and never rewinds devices.
Retired instructions and runner calls keep their independent exact budgets.

Host-mode interruptible HLT requests a blocking wait up to 10 ms, shortened
to the next deliverable timer deadline. Every wait returns to the normal
serialized service/input pump; CLI/HLT remains terminal. Pending IRQs do not
wait, masked earlier timers do not hide a later eligible deadline, and no
wait occurs after the call cap. The existing deterministic deadline helper
is reused on isolated peripheral copies; its source/default path is unchanged.
No virtual idle ticks or retired instructions are invented in host mode.

The 10 ms value bounds the requested idle sleep, not host scheduling or an
active CPU slice. Existing active service intervals remain 8,192 retired
instructions; provider sampling is at most 256 CPU polling boundaries apart.
The provider and devices are serialized on the CPU thread. No timer thread
or asynchronous access to guest RAM was added.

Focused fake-clock replay controls passed: fractional partition invariance,
both clock ratios, one RTC second, PIT/UART agreement, TSC offset and wrap,
backward/provider/overflow failures without clock/device partial commits,
earlier timer waits, pending/masked IRQs, IF/shadow eligibility, wait failure,
and actual guest STI/HLT -> IRQ7 handler -> serial K -> CLI/HLT execution.
That guest retires 14 instructions regardless of three host waits; a two-call
cap stops at four retired instructions after one wait. Provider/read/wait
failures stop explicitly with no invented guest exception.

Unchanged gates passed: replay-service, x64-pit-hlt-wake and
linux-replay-budget. Full logs are alongside the CPU logs with prefix
`/workspace/scratch/2c4a84bc3181/skrillex-host-clock-` (`replay-test.log`,
`replay-build.log`, `default-*.log`). Tests use host reference execution.
## CLI checkpoint and review

`--clock-host-monotonic` now explicitly selects CLOCK_MONOTONIC and bounded
nanosleep; duplicate/value forms are rejected. Start/end logs record selected
rates, clock failure reason and wait counts. `--rtc-host` and statistics remain
independent. The measurement-only target rejects the new option.

`make check-replay-host-clock` passes, including the UART timeout IRQ deadline
and a separate real CLI guest/controlled POSIX boundary: no default clock
calls, same serial output with the option, two retired instructions over a
one-wait/two-call HLT cap, EINTR, read/wait failure, backward timestamp, invalid
timespec and uint64 nanosecond overflow. The unchanged statistics CLI control
also passed with its original fixture and default/progress byte equivalence.
Full CLI logs: `skrillex-host-clock-cli-build.log`, `-cli-test.log`,
`-stats-default.log` in the same scratch parent directory.

Independent read-only review by repo_state of CPU/replay commits 6322383 and
5ac2a4d found no concrete blocker in default behavior, staged clock values,
offset/overflow math, deadline probe isolation, HLT event-pump entry or exact
accounting. Reviewer did not run tests or review the subsequent CLI delta.

See `docs/host-monotonic-clock.md` for the user-facing contract. No physical
run, clock performance measurement or stock boot claim is made. Local cross
compiler/QEMU were unavailable; native AArch64 remains a later qualification.
