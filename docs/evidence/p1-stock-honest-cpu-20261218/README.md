# Stock Ubuntu with the honest CPU feature mask

## Observed result

The original Ubuntu 6.8.0-151 kernel executed with actual CPUID leaf-1 EDX
`0000a170` and stopped its initialization at:

```text
[   13.584069] x86/fpu: Giving up, no FPU found and no math emulation present
```

There is no `/init` marker and no kernel-panic marker in this run. The kernel
remained in its refusal loop. After preserving the logs and checking the owned
process starttimes and executable, the coordinator stopped this experiment.
Raw exit **−15** is an external SIGTERM result, not a natural interpreter stop
or a timeout. No guest frame, KDE session or guest acceleration was observed.
This is a hosted software-rendering control, not a physical Switch result.

## Exact experiment identities

| Item | Value |
| --- | --- |
| Source commit | `0d04fe6fe3e4d69ab48af848053f99de344b12d1` |
| Source tree | `fd962c8df55d96fb0e8c19f2b8a4a079c260b5f7` |
| Runtime SHA256 | `9d4d932d05628f80223b6d899ec57b930cfa451221db3deca654d7d479a9ba4d` |
| Kernel SHA256 | `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be` |
| Expanded initrd SHA256 | `fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874` |
| Source rootfs and both final writable copies | `32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202` |
| Successful launch plan SHA256 | `abf35e3489e72fe3a248205be2d4a50323efc8eb1290a88977d1d1c1ab6ef664` |
| Serial SHA256 | `eea51a79317678ccdfa3953ca34b8268a8ed717bfd08e43fd1ad1c67fb9270a8` |

The build deliberately omitted the historical partial-x87 advertisement. The
actual original-loader classifier read back EDX `0000a170` and rejected ISA
baseline one. Later source integrations are not retroactively included in this
binary. The new ordinary build profiles independently omit that override too.

Each experiment received its own copy of the original 3 GiB disk. The kernel
and userspace files were unchanged. Initrd container expansion preserves both
original CPIO archives byte-for-byte, in their original order; it is recorded
as a container transformation, not an original compressed-container launch.
The runs used 1536 MiB guest RAM, a 6 GiB host address-space ceiling, reference
execution, one 1280×720 llvmpipe scanout, 8 billion instructions, 1.1 million
calls and a 7200-second outer bound. No guest input command was sent.

## Both attempts are retained

| Attempt | UTC interval on 2026-12-18 | Result |
| --- | --- | --- |
| `stock-baseline-honest-01` | 18:10:00–18:10:02 | Exit 2 before guest instructions. The supervisor retained its preflight exclusive disk lock, so the production disk backend could not acquire its own lock. Empty guest serial. |
| `stock-baseline-honest-02` | 18:17:31–18:21:43 | Actual original kernel execution, followed by its no-FPU refusal. The supervisor released its checked preflight descriptor immediately before launching the runtime; the runtime then owned its exclusive disk lock. External stop −15. |

Directories are under `/srv/mirbi/memory/projects/p1-proshka-20261218/`.
The first attempt was not relaunched or overwritten. The retry's separate disk
started and ended at the original hash. The source disk also remained unchanged.
The old `whole_guest_started` field means process launch; the serial and
instruction evidence are what establish actual guest execution in attempt 02.

The lock fix has a separate test using the frozen production disk backend:
holding the preflight lock reproduces the attach failure; releasing it lets the
backend open; a second concurrent writer remains excluded; an exact write and
lock release on close are checked. Independent admission tests cover a valid copy, changed bytes through separate
identity/hash controls, hard links, symlinks and a replaced inode.
Review outputs and test sources are included in this packet.

The last periodic observation is **172,225,876 retired instructions / 22,982
calls**, RIP `ffffffff83aceae5`, across 43 progress records. There is no final=1
runtime statistics record. This is not an exact final or refusal instruction
count. All three original owned processes were absent after termination.

## Corrected derived frame count

The initial unpublished derived summary counted the number of capture artifacts
as frames and recorded one. The sole artifact, `capture/events.jsonl`, contains
exactly one renderer **open** event and no frame event or frame image. The
authoritative `attempt-02/final-observation-v2.json` therefore records **zero
guest frames**, one capture artifact and one open event.

The original summary, its original export manifest and the complete initial
archive remain intact. The corrected export explicitly supersedes their frame
count; raw serial, runner and capture bytes were not changed. The first export
correction script failed because the original manifest was only inside the
archive. Its successor reads and verifies that original manifest before writing
new correction files; both scripts are preserved.

## Packet verification

Run from this directory, or pass its absolute path as the positional argument:

```sh
python3 verify.py
python3 -O verify.py
```

The verifier checks every sealed file, both export manifests, archive bytes,
the corrected summary, raw capture events, refusal text, periodic counters,
external-stop attribution, unchanged disk hashes and experiment separation.
Its checks use explicit exceptions and remain active under Python `-O`. Eight
resealed negative copies are rejected in both modes (16 executions), covering
false frame/final counts, stop attribution, disk identity/hash, physical claims,
extra capture files and a silently rewritten initial summary.
Independent review confirmed the raw facts and original/corrected archive
provenance. It also exposed a verifier omission: a fully resealed wrong stop
PID could pass. The follow-up binds the sent signal to the requested and
launched supervisor identity, runner identity, timeout, three absent processes,
stop-time bounds and preserved log-prefix receipts; all three archives are
compared with their extracted bytes. The original review and its successful
wrong-PID counterexample remain in `independent-review/`. Six additional fully
resealed mutations now fail in both normal and optimized Python, including
the original wrong-PID counterexample, wrong runner/absent identities, changed
prefix bytes/receipt and a changed initial archive (12 executions).

The packet proves the recorded experiment and refusal; it does not qualify
complete x87, MMX, FXSR, SSE/SSE2 or a full AMD64 baseline advertisement.

## Development consequence

The next dependency is truthful x87 implementation: qualified state, memory,
arithmetic, conversion and exception semantics. The x87 value-memory lane and
portable ext80 foundation are active. MMX shifts/multiplication and the broader
prefix/address/exception audit continue independently. Unmasked SSE work is
retained for the later baseline closure. No guest libc, kernel or ISA gate is
patched to bypass this refusal.
