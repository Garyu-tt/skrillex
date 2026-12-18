# P1 continuation — 18 December 2026

## Goal and ownership

Continue Skrillex, Exoboot and the Exodus execution layer from the preserved
development state. The target is a standard x86-64 Linux distribution reaching
KDE on the physical Nintendo Switch, then verified guest graphics acceleration.
Keep the original distribution kernel, libc, systemd, KDE, Mesa and applications.
Fix incompatibilities in the translator, virtual devices or native backend.
The same principle applies to future Windows guests.

Proshka coordinates integration and is the sole physical USB operator. Separate
workers qualify instruction compatibility, native-cache performance and USB
transport. Build/test workers must not open another serial owner. Accepted S27,
slot A, common IPL, original SD contents and original guest inputs remain the
rollback baseline.

The shared queue is maintained in
[Exoboot P1-TASK-QUEUE](https://github.com/Garyu-tt/exoboot/blob/p1/continuation-20261218-proshka/docs/P1-TASK-QUEUE.md).
Do not restart from old B130 source or discard the preserved checkouts.

## Exact source recovery and integration

| Step | Local commit | Evidence / identity |
| --- | --- | --- |
| Published runtime continuation | `4348d94fb02d98e84c28ff6bdbc4f1d80adb6d24` | Parent of this continuation, PR #1696. |
| Restore frozen native v2 | `438e188c5f18d78c90974e969407e9027626b973` | Exact tree `974931d498cceb6ca1e21275ff99f9cd7b9570e4` of the original `a578f58150ab0d2fff54311e8d6b8ac68328def0` bundle. |
| Restore software frame receiver | `2a2c97fd5854f83a3e1f9e07108b51e59dfde8c7` | Integrates previously qualified receiver without replacing v2 seed/statistics work. |
| Integrate upstream input | `346deb1` | Recovery and strict UTF-8 changes through upstream `bc987bed0e3213667d587c54b741f266ee903117`. Six virtio suites pass. |
| Add stock-loader SHUFPD | `5f00a9f37cb681d0f84579ee10dc63b781b581ca` | Cherry-pick of qualified `345c27671286709be160e222d3935237e04acc58`; tree `55071e66b19cc20862d7679a598f5ea9e33395b0`. |
| Native cache prefix revalidation | `37c66b9c6fd4dbb337d325592789675758e9b64f` | Cherry-pick of qualified `af9c8c431f69cd3a1a6b4efe28b725cda7f89c13`; tree `e39c1599cfdcc39d8d88baa26dfc7a2dbc14d30e`. |

The original old worktree metadata referenced a missing parent directory.
Recovery used isolated new clones and alternate indexes; original snapshots,
uncommitted source and build directories were left intact. The bundle recovery
uses the published parent and verifies the recovered tree, rather than inventing
ancestry for missing local commits. GitHub API publication produces different
commit metadata; exact tree equality is the source equivalence check.

## Actual boot state

The earlier `/init`, three cold runs and S27 interactive shell are retained.
S28 added physical dynamic-musl process/TLS/futex controls; S29 added original
Alpine userspace and a virtio-block read/write/remount result. Neither is a KDE
desktop acceptance result.

The complete physical S30 log has now been recovered. The original Ubuntu
kernel loaded its standard `virtio_gpu` driver and reported a framebuffer,
one scanout and two capability sets. The diagnostic init explicitly reported
`driver-load-only`; its launcher later ended at the external timeout, raw 143.
Last printed retirement was 3,384,469,955. This is not guest rendering, a full
stock-rootfs boot, or a KDE result. The paired Exoboot continuation preserves the
complete archive and final logs, not just the previously published live prefix.

The first hosted full original Ubuntu attempt also has a recovered final result:
exit 3 after 1,877,687,104 retired instructions, unsupported opcode `66` at
`0x748ed995c2d0`. The unchanged dynamic loader contains SHUFPD at offset
`0x1e2d0`. The exact 192-byte / 29-instruction loader fragment reproduces a
failure on the old translator and passes with this implementation. Live mapping
and later opcode bytes in the original full run were redacted with host RNG;
therefore attribution is a strong candidate, not an asserted live proof.

See [SHUFPD qualification](p1-ubuntu-userspace-shufpd.md) and its original-stop,
before/after, ARM64 and independent native-x86 evidence. No guest library was
changed to accommodate this instruction.

## Current full Ubuntu continuation

Frozen source `5f00a9f...` builds `ld16-reference-software-capture`, SHA256
`5a79402dfea08ba561b81f4fd14e3d40cf22b478ad8a9cc970bfd7a26ba00da3`.
The new hosted run is under
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-capture-01`.
Its supervisor was launched at 14:17:09 UTC (16:17:09 Kyiv), PID 1226777,
starttime 179729015. Inspect its actual `started.json`, process identity and
result files before declaring it running, finished, failed or accepted.

The plan SHA256 is
`ebbe794042dc82b32c1eb57af2fce0be69cbdfb85a2b66cf9e2f090adc859f44`.
It uses a fresh writable disk copy, 1536 MiB guest RAM, an 8-billion-instruction
budget, 1.1-million-call limit and 7200-second outer deadline. The original
kernel, original initrd and original rootfs source hashes are pinned. The guest
targets `graphical.target`; a serial prompt does not trigger an early stop.
One connected 1280x720 software scanout archives bounded RGBA frames.
The one-instruction preflight confirmed llvmpipe and one connected scanout;
that preflight is not a desktop boot.

An integrated ARM64 NVIDIA-presenter build of `37c66b9...` is the next physical
runtime candidate. Build completion and physical execution must be recorded
separately. Do not silently substitute the hosted reference binary for a
physical native result.

## Exodus performance and concurrency

[Native-cache prefix qualification](P1-NATIVE-CACHE-PREFIX-20261218.md) measures
74.79% fewer requested executable bytes and a 35.28% lower median time in a
paired AArch64/QEMU component workload. It preserves current page walks,
execute permissions, A-bit staging, executable aliases, memory transactions
and fault semantics. Both cache geometries and the independently requested
warm PTE-alias test pass; a broken-refetch mutant fails the expected parity
assertion. This does not establish a Switch or whole-boot speedup.

The native arena still has exclusive ownership. A single virtual CPU cannot
be split across physical cores merely by running consecutive x86 blocks at
once: precise exceptions, retirement order, MMIO, atomics, interrupt boundaries
and x86 memory ordering remain architectural obligations. The next useful
parallelism experiments are off-thread translation of immutable code snapshots
with checked publication, and per-vCPU ownership for independently scheduled
guest CPUs. Neither capability is implemented or claimed by the prefix change.

## Resume procedure

1. Read the shared queue and the current full-run receipts; do not relaunch a
   live or completed sample or reuse its writable disk.
2. Verify branch heads and exact tree/binary/input hashes before integration.
3. Keep the existing serial owner; only the coordinator may perform a physical
   transfer, NCM transaction or launch. Check the real host boot/process state.
4. Fix the first reproducible failure in the appropriate platform layer and
   qualify the narrow semantic change before another full attempt.
5. Append evidence and update this checkpoint, the shared queue and PR #1704.
   Preserve failed attempts and original working configurations.
