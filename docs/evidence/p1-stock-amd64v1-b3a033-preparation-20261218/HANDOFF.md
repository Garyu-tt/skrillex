# Corrected hosted stock probe: preserved unlaunched

## Ownership

Root owns physical Switch/USB and the concurrent WSL native build. This lane
builds on the cloud host and accesses Yoda Linux only. No laptop compilation,
physical command, guest command injection or old result mutation belongs here.

New VM directory:
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-amd64v1-b3a033-01`

Preparation is complete as of 2026-12-18T21:16:59Z; **no new guest was started**.
Existing reused supervisor admission requires 4 GiB MemAvailable. The last
pre-admission record has 3315703808 bytes available versus 4294967296 required.
Disk admission passes (30419693568 bytes available versus 3 GiB required).
`pre-admission-01.json` records `admission_satisfied=false`. The full supervisor
was not invoked; this is a real pre-admission refusal, not a failed guest boot
or a claim that its full `--validate-only` gate completed. Root explicitly
decided to preserve the candidate unlaunched, retain the 4 GiB guard, and keep
physical S33 as the primary run. Do not lower the threshold, poll resources
repeatedly, or terminate unrelated Java/llama/pilot-entry infrastructure.

## Frozen identity and completed controls

- Local commit: `e0443718a45e66619fb86c4fc1d027e632b36043`
- Published commit: `b3a033fa20ade974e2ad7276a0cd155670b989cc`
- Source tree: `bb04096c8d3f56e8f28767d70463ab4d6754a1c3`
- Cloud source worktree: `/workspace/scratch/2c4a84bc3181/skrillex-hosted-b3a033`, detached and clean.
- Runner: 471832 bytes, SHA256 `a72f6d375db657a6183c8d479bde2a999120ee94ac8812795782cb6e545a7f83`
- Package: 1483519 bytes, SHA256 `36d9d5bb0ba674d8aae8297fbddd2ac930a7eb4c5f04bf63e08c4a3ec7b4da8f`
- VM plan: SHA256 `ef06e009e99afc381ff27979ec93ff28f67f04188cee0da533e14df1d1141394`, 70 pinned files.

Build took 24.55 seconds. Both original loader initializer profiles passed;
the new complete experimental profile also passed x64-system-syscall: 84
atomic MSR refusals, seven CPL0/CPL3 frame/IRET recoveries, paired syscall
controls and final success marker. Exact commands, flags, binary hashes and
outputs are in `runtime/build-result.json`, `runtime/controls.json` and small
control logs locally and on the VM. Native AArch64 is not claimed by these
host-reference tests. The new VM runner's dependency/CLI usage check returned
expected status 2. Source and package hashes matched after transfer.

## Preserved inputs and unchanged bounds

Read-only reuse of the ac46 case's immutable compressed base and existing
Linux VM dependency libraries is explicit in the plan. No repacking or VM
installation occurred. Original kernel SHA `fc6f2a37…6453be`, expanded CPIO
SHA `fa861607…a05874`, original ext4 SHA `32cf6249…010b202`, compressed base
SHA `91d4da61…67d5f` remain pinned. Fresh COW path is
`inputs/ubuntu-desktop.cow`, currently absent, bounded at 704 MiB.

Other bounds remain 1536 MiB guest RAM, 8 billion retired instructions,
1.1 million calls, 7200 seconds, 6 GiB RLIMIT_AS and 64 MiB per log. Capture
is only the first 16 real 1280×720 headless software scanout frames; this is
not physical output or KDE acceptance. Same original stock command line.

Old ac46 supervisor/timeout/runner IDs 1931565/1931699/1931700 were confirmed
absent before preparing this run. Its finalized result and input hashes
remain intact. New runtime currently has no supervisor or runner PID.

## Resume

Root will notify this lane if the hosted probe becomes useful and memory is
available. Then run the preserved supervisor's
`--validate-only --plan-sha256 <exact hash>` gate, then launch it under an owned
background supervisor and record supervisor/timeout/runner starttimes. Keep
all logs on the VM; `observe_probe.py` emits bounded milestone checkpoints.
No quiet kernel interval is a reason to restart this frozen candidate.
This hosted pause does not stop or replace the ongoing physical task.

This packet retains the exact plan with all 70 pins, actual pre-admission
record, package receipt, build identity and original control outputs. Full
build logs, runtime, source package and scripts remain in the local preparation
directory `/workspace/scratch/2c4a84bc3181/hosted-b3a033-01` and on the VM.

## Alternative WSL feasibility — 2026-12-18 21:30 UTC

Root requested one read-only budget check while physical S33 runs. All four
original stock inputs are resident on the laptop, including the expanded CPIO
in preserved runtime02 inputs. Exact paths and expected prior hashes are in
`wsl-feasibility-20261218.json`; only presence and size were checked during this
feasibility pass, so these are not new hash-verification receipts. The exact
b3a033 runner remains available in cloud preparation; no rebuild is needed.

Do not launch on this observation. WSL reports 7,488,270,336 bytes available,
but underlying Windows has only 1,785,118,720 bytes free physical memory,
below the unchanged 4 GiB reserve. VmmemWSL working set is 836,591,616 bytes,
and WSL cached memory is only 609,894,400 bytes: the nominal guest reserve is
largely future balloon capacity, not resident memory available for reclamation.
Windows volume has 37,022,134,272 bytes free; disk is not the blocking gate.

Host libslirp exists; no host x86 VirGL library was found in the bounded known
dependency locations, and the complete dependency closure is not qualified.
No laptop candidate, runner, COW, large transfer, install or compile was created.
No service was stopped, no swap/memory tuning applied, and runtime04/physical
S33/USB/serial were untouched. The Mirbi VM candidate and its refusal remain
unchanged; no repeat VM memory polling. Root owns any future admission decision
after a changed resource budget, full input-hash validation and host controls.
