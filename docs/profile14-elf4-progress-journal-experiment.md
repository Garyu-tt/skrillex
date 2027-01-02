# Profile14 ELF4 progress-journal experiment

Status: experiment specification only. No runtime change, hardware execution, or root cause is claimed.

Related issue: #1224. Preserve the existing frozen runtime and its evidence byte-for-byte. All instrumentation belongs in a separate compile-gated candidate asset and branch.

## Existing proof boundary

The recorded physical Switch run reached mailbox `state=3`, `CurrentEL=12` immediately before the call to `skr_linux_direct_elf4(&inputs, &report)`. This proves arrival at the call boundary; it does not prove entry into the first instruction of the function or retirement of a guest x86 instruction.

The observed 600003 ms timeout occurred once. Deterministic repeatability is not established. Cache and memory-attribute hypotheses remain unproven.

## Instrumentation layout

Use only the diagnostic mailbox words 88..95, as reserved by the issue. Define a versioned record with:

- magic and format version;
- monotonically increasing phase sequence;
- phase identifier;
- phase-local progress value;
- guest RIP or runner checkpoint where valid;
- CRC over the preceding record words.

Write fields first and publish the sequence/commit word last with the required ordering and cache maintenance. A reader must reject an unknown version, torn sequence or bad CRC. Never interpret an all-zero record as progress.

Suggested phase boundaries:

1. entry to ELF4 function;
2. input validation complete;
3. software SHA-256 complete;
4. guest memory clear/layout complete;
5. initial stack and CPU state prepared;
6. runner entered;
7. first translated block dispatched;
8. periodic bounded runner heartbeat;
9. final report prepared.

The heartbeat must not perform unbounded logging or materially alter the guest execution path.

## Diagnostic cache experiment

A separate compile-time option may enable the A57 instruction cache for the diagnostic candidate only. Record the relevant control-register value before and after the change and verify the readback. Keep memory mapping attributes unchanged in the first experiment so that I-cache and Normal-memory mapping hypotheses are not changed simultaneously.

Do not change the fixed 600000 ms deadline for the first instrumented comparison. Do not combine cache changes, mapping changes and workload changes in one candidate.

## Report integrity

Before any successful final report/STOP publication, clear the transient progress journal, perform the required clean-cache publication sequence, and verify the cleared journal from the consumer side. A failed or timed-out run must retain its diagnostic snapshot for analysis.

The final report CRC and STOP protocol remain authoritative. The progress journal is diagnostic only and must never be accepted as a successful runtime report.

## Required evidence

For every run, retain:

- source commit and build flags;
- exact runtime asset size and SHA-256;
- pinned kernel/initramfs hashes;
- device/profile identity without secrets;
- initial and final mailbox snapshots;
- journal records with CRC validation;
- elapsed time and termination reason;
- whether runner entry and guest instruction retirement were independently observed.

First validate the journal encoder/decoder with synthetic torn-write, bad-CRC, unknown-version and sequence-wrap fixtures on the host. Then build the diagnostic AArch64 asset. Physical execution remains a separate explicitly authorized step; no slot activation or firmware mutation is part of this experiment.

## Stop conditions

Reject the candidate if it changes the frozen artifact, writes outside the reserved mailbox region, publishes a success report while a journal remains active, or cannot distinguish call-boundary arrival from actual runner entry. Do not infer a root cause from a longer timeout alone.
