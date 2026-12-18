# Optional aggregate statistics for Linux replay

`--runtime-stats` adds one `runtime-stats` line after each existing progress
boundary, and one final line when the execution loop ends. Use the existing
`--progress=N` to select the observation cadence. Without that option, statistics
still produce a final record. The original `progress retired=... calls=... rip=...`
format is unchanged.

This is a host adapter observation. It does not change the CPU translator,
guest clock, instruction/call limits, cache size, associativity, invalidation,
host event service, or guest inputs. It does not enable the existing optional
two-way cache mode. No default monotonic clock reads or statistics output are
added. The shared/freestanding replay loop has no clock or stdio dependency.

## Meaning of a record

- `retired`, `calls`, and `rip` describe the same completed slice boundary as the
  adjacent progress line. `final=1` labels the final snapshot; it can repeat the
  last progress boundary without adding a result to the totals.
- `results` counts actual returned core results, including a partial or failing
  final result. `native-blocks` and `cache-hits` are sums of the **existing raw
  `SkrX64RunResult` fields**, collected once per returned slice. Reference mode
  can have reference cache hits and zero native blocks; `mode` identifies it.
- `status` is the numeric `SkrX64RunStatus` of the last returned result, or the
  runner's initial status when no CPU result was returned. `accounting-fault`
  preserves the existing retirement-accounting failure flag. No derived hit
  percentage is printed: raw result fields can differ in when they count a
  failing execution, and a reference hit is not a native hit.
- Each cumulative counter saturates at `UINT64_MAX` and sets the sticky
  `counter-overflow=1` flag. Saturated values must not be used as exact ratios.
- `elapsed-ns` is host `CLOCK_MONOTONIC` elapsed time from immediately before
  `replay_execute`, including execution, host service and reporting. It excludes
  earlier image preparation, native decompression and seed installation. The
  clock is read once at start and once per report, never per block. `clock-valid=0`
  marks a failed, backwards or unrepresentable clock interval; its elapsed value
  is zero and guest execution continues unchanged. A clock failure is sticky.

The optional callback only receives aggregates, RIP and status. It receives no
GPR, XMM, guest-memory, packet or entropy contents. The `--rng-seed-host` diagnostic
redaction remains effective when statistics are enabled.

## Qualification

The unit test executes a real 6,000-iteration guest loop over three CPU slices.
An independent sequence of direct core calls supplies raw counter sums, which
are compared to each progress and final adapter snapshot. The same comparison
covers a real unsupported instruction after partial execution. Disabled and
final-only reporting retain the same guest registers, RIP, flags, status,
retirement and call count. Numeric controls cover saturation, exact maximum
nanoseconds, subsecond borrow, invalid nanoseconds, backwards time and overflow.

The CLI test executes the existing small yielded REP/COM1 guest. It compares
normal output byte for byte after removing only the added statistics lines,
checks the unmodified progress values, validates final-only and duplicate-option
handling, and exercises the real host monotonic clock. A clearly separate test
clock fixture proves zero calls by default, exactly start-plus-report calls when
enabled, and unchanged guest outcomes after start/report clock failure or
backwards time. The combined host-seed option also checks diagnostic redaction.

Host reference controls:

```sh
make check-replay-stats
python3 -B tests/linux_replay_cli.py build/linux-replay
make build/replay-service
build/replay-service
```

The real AArch64 fixed-cache counterpart uses the existing native configuration
and arena. It is separately qualified; the host reference pass is not a native
pass:

```sh
make build/aarch64/replay-stats build/aarch64/ld16-fixed-replay
qemu-aarch64 -cpu cortex-a57 build/aarch64/replay-stats
python3 -B tests/linux_replay_stats_cli.py native \
    qemu-aarch64 -cpu cortex-a57 build/aarch64/ld16-fixed-replay
```

These small controls establish accounting and observation behavior. They do not
measure Switch performance, a whole guest boot, KDE, or a cache optimization.
An unchanged physical run must not be relabeled as using this option.
