# Future SSE address + host-clock combined qualification

Isolated branch `qualify/sse-clock-combined-20261218`, base
`6989c52e38caec04a684e33941000c2375196e83`. The following existing commits were
cherry-picked without conflicts, preserving their individual changes:

- SSE address: `2666ed4ac1f45394767c0a90afc69885b89a1cfc` -> `9705467`.
- CPU clock: `6322383b7230a975f542799980a33ad34da3a3c6` -> `c0993d4`.
- Replay clock: `5ac2a4db08615769d16ea0d6c6160a659627000c` -> `c1819a1`.
- Clock CLI: `ce3d34e980f703b2a0b2908b8a80cdb45413628b` -> `9dfc37a`.

The SSE operand-check hunks and clock polling/TSC/save-state hunks are separate.
The clock changes extend public configuration/result structures: all selected
consumers must be rebuilt from the same headers. No old runtime objects or
native05 components are replaced. Numeric libraries keep their interfaces but
will be freshly built for qualification too.

Read-only review of the final clock CLI found no blocker: the host provider is
explicitly selected, timestamps are checked, waits are capped at 10 ms, EINTR
returns to the event pump, duplicate/value forms are refused, and the existing
measurement target rejects the option. The NULL-provider deterministic path
remains separate. This is not a full guest boot or a performance claim.

## Test-only qualification additions

The original replay fixture hardcoded REFERENCE. It now runs the same five
guest HLT/provider cases in each available backend, retaining its old summary.
The CLI fixture accepts an optional execution-mode argument (reference remains
the default). A focused TSC target reuses the existing provider controls and
six CPL0/CPL3 deterministic partition/wrap cases, stopping before the unrelated
legacy INT3 sentinel assertions in the broad CPUID fixture. No sentinel
expectations or production semantics were changed for qualification.

Mandatory AArch64 native markers will be checked explicitly, not inferred from
generic PASS output. The existing ordinary CPUID/timer/budget/service gates
remain the deterministic/default controls. The address gate must include both
runner modes and all five experimental CPU flags; both numeric archives must
be linked for that profile. No fixed-cache or observer additions are included.

Host `check-replay-host-clock` and the focused TSC target pass.
Independent read-only review of these test additions by `/root/handoff_audit`
found no blocker. The fresh AArch64 qualification below is complete.
Full local logs are in `/workspace/scratch/bbd0941aa1fa/sse-clock-validation/`.

Only the pre-existing laptop cross-toolchain/QEMU may be used in a fresh owned
directory. No installations, Switch/USB commands, full guest probes, or changes
to frozen native05/S33 belong to this task.

## Completed AArch64 qualification

The tested source commit is `b0079ba561b72b7127e65ee2b1e80f8c16a592b3`,
tree `6a3c76c30eae898ac19d2a540c255bac6d540dc1`. This evidence commit changes
documentation only. The test-only changes in b0079ba are separate from the
four production commits listed above; no production repair was needed while
qualifying their combination.

The existing laptop WSL toolchain was reused: GCC 15.2.0, QEMU 10.2.1 with
`-cpu cortex-a57`. Tool hashes are recorded in `qualification.json`. Source
was staged into the new owned directory below by applying a verified Git
binary diff to the already pinned c6e936 source archive. The compressed patch
SHA256 is `15a846fe3c225c7b8c01f9f20c5b90c504ac6837ef5c0c14d24adf59672d9dc2`;
the uncompressed patch SHA256 is
`20c6016ebb8ad854b82df5a5940b5ecc96d5a5c4b53d095ab5b304aa9d91c453`.
All 544 selected files under Makefile, include, source, third_party, tools and
tests matched before and after the run, with the sorted path/NUL/SHA256/NUL
manifest digest `aa6ee6ec8f989299c42df4ef42e8dfdf90c06c856992870c1f70541529eb2131`.
The Windows-mounted filesystem reports different executable mode bits; this
check establishes exact build-input bytes, not preservation of Git modes.

Fresh static targets were built with `-O2`, `-UNDEBUG` and these exact flags:

```text
-DSKR_DIAGNOSTIC_TRACK_OS_XMM
-DSKR_DIAGNOSTIC_X87_SOFTFLOAT
-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT
-DSKR_DIAGNOSTIC_SSE_UNMASKED
-DSKR_DIAGNOSTIC_PROBE_AMD64_V1
```

All five full-profile targets link the freshly built x87 and base SoftFloat
archives. Their hashes are respectively
`a88232293b49d520c67c84e78f583df80e2e7bbb437e61b50f169798e00bb4b1` and
`05d596ce35c22ba9f7d98feb802e6f8e11c29666e31598bd09341e8d259a4433`.
The verifier checks the actual compiler commands, required flags, static
linking and both library paths, as well as binary and source hashes. No old
runtime objects were reused. Vendor-integrity checks passed.

| Fresh control | Result |
| --- | --- |
| SSE_FLOAT/SSE_CONVERT address faults | 2800 atomic refusals, 120 CPL0/CPL3 frame/IRET recoveries, 160 priority controls; PASS |
| Focused TSC | Explicit reference and native deterministic partition/wrap/provider markers; PASS |
| Host-clock replay | The same 5 HLT/provider cases in each backend; PASS |
| Host-clock CLI | Separate reference and native runs, including the unselected/default path, real synthetic-guest I/O, bounded HLT, EINTR and provider errors; PASS |
| Ordinary CPUID and INVLPG | Reference and native; PASS |
| Ordinary PIT/PIC HLT wake | Reference and native; PASS |
| Ordinary replay accounting and service | Existing deterministic budget and serialized-service controls; PASS |

The exact address marker is
`SSE address faults: native=0 atomic=2800 recovery=120 priority=160 PASS`.
Here `native=0` counts the unavailable actual AMD64 signal oracle on the ARM
host; it does not mean the AArch64 backend was skipped. The other counts are
the sum of both runner modes. The earlier actual-AMD64 oracle remains in the
separate address-fault evidence and is not reattributed to this source.

Explicit native markers are retained in `results.txt`; generic PASS lines
alone were not accepted. Full-profile ordinary CPUID's unrelated old INT3
sentinel assumptions were not changed: its clock behavior is covered by the
focused target, while the original broad suite runs in its ordinary profile.

## Retained artifacts and limits

All commands completed with exit 0. The driver used 2 parallel compilation jobs,
a 2 GiB per-process address-space cap, 360 s per build stage, 120 s per control and
a 1200 s overall cap. The CLI fixture retains its 10 s per-child timeout. A single
MCP transport timeout did not stop the owned PID 21522; that same process was
observed continuing and was not launched again.

Full builds, scripts, logs and binary files remain under:

```text
/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-sse-clock-bbd0941-01
```

The authoritative remote files are `qualification-v2.json` and
`verification-v2.log`; the former is copied here as `qualification.json`,
SHA256 `71dab39910ac72dbd9f7a31f368637ddad113945437a09ec655dbc4664c101c3`.
The first verifier incorrectly included its still-open output log in the
artifact hash list. It is retained, and v2 uses a fixed list of completed
logs instead; no source, build, binary or test result was changed or rerun.

This is QEMU user-mode AArch64 reference/native qualification. It does not
qualify physical clock accuracy, performance, the fixed native cache, complete
Linux boot, graphics or a desktop. The SSE fix covers the two named floating
families and retains the prior refusal for 64-bit wrapped spans; other aligned
SSE memory families were not changed. All future runtime consumers must be
rebuilt together because the optional clock API extends public structures.
Native05 and physical S33 remain untouched.
