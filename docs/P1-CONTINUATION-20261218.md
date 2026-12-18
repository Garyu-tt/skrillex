# P1 continuation — 18 December 2026

Current physical outcome: S31 has ended. The unchanged Ubuntu kernel reached
`/init`; original glibc rejected the incomplete AMD64 baseline and init exited,
causing a kernel panic. The identity-checked external stop is recorded as raw
143 at 17:27:07 UTC on the device clock. Complete final logs and the full COW
overlay are preserved in Exoboot PR #290. No KDE or guest graphics acceptance
is claimed. New CPU component work is described in
[CPU integration](P1-CPU-INTEGRATION-20261218.md); it was not used for S31.

Recorded hosted outcome: 17:09:29 UTC (19:09:29 Kyiv). Both frozen f393
hosted runs have ended. The original gzip run reached `/init`, failed the
stock glibc baseline ISA gate and panicked; it was sealed and externally
terminated at 16:52:34 UTC. The separate losslessly expanded-initrd run
stopped naturally on an original-loader PMINUB instruction. Its exact
fingerprint, full final logs and qualified fix are preserved below. Neither
run produced a guest frame or reached KDE.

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
| Opt-in executable fingerprint | `669e8794244d4a866494cceac4586bd5105a9c0b` | Qualified 15-byte RAM-only probe; preserves MMU A/D state, original fault attribution and default seed/register redaction. |
| Compressed base, bounded COW and boot-input release | `0b1b649646da9191bdf2c2de7f8fe2d292a6abc6` | Integrates `11c2b83d8d7a13c097b9c7b02308fd6e8d9955f5`; original 3 GiB logical content verified through the production reader, malformed-container/I/O controls and ARM64 VirtIO qualification. |
| CET-disabled RDSSPD/Q compatibility | `f393c2468a791dbaf3c8d740eebcc2539623e246` | Integrates qualified `061df520a037d068ebc20f245180d755b9fcfe3d`; tree `a3a37993b2203f63f440b75341591e6fed73adf5`. |
| Exact original glibc ISA-gate regression | `31a6b93` | Integrates `bf7f088`; original loader classifier/property branch reproduces baseline rejection without changing guest libc or CPUID. |
| Original-loader PMINUB | `80616095798cd1868954503214ad42bd69df5487` | Integrates qualified `11c50ef473c336055ffe8b6e4a7be67854021330`; original block, native AMD64 oracle and ARM reference/native controls pass. CPUID unchanged. |

The original old worktree metadata referenced a missing parent directory.
Recovery used isolated new clones and alternate indexes; original snapshots,
uncommitted source and build directories were left intact. The bundle recovery
uses the published parent and verifies the recovered tree, rather than inventing
ancestry for missing local commits. GitHub API publication produces different
commit metadata; exact tree equality is the source equivalence check.

The runtime source publication in
[PR #1704](https://github.com/Garyu-tt/skrillex/pull/1704) is remote commit
`6dba7266aadb782a97ff2f71030f100a8fd7b156`, with the exact f393 tree above.
Later component and evidence commits advance the PR head without changing
these historical frozen run identities. The coordinator's publication receipt records successful
`factory-evidence` CI check `50327722964`; inspect the
[PR checks](https://github.com/Garyu-tt/skrillex/pull/1704/checks) for later
updates. Source publication, component checks, hosted guest execution and
physical acceptance are distinct evidence stages.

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

| Frozen source / VM directory suffix | Actual outcome |
| --- | --- |
| `5f00a9f...` / `stock-desktop-capture-01` | Natural exit 3 at 14:57:12 UTC after 1,876,976,031 instructions, unsupported F3. No fingerprint in this frozen binary, zero GPU commands/frames. |
| `669e879...` / `stock-desktop-fingerprint-01` | Natural exit 3 at 15:44:57 UTC after 1,862,758,333 instructions, 229321 calls. The complete executable window identifies original-loader RDSSPQ; zero GPU commands/frames. |
| `f393c24...` / `stock-desktop-rdssp-01` | Actual `/init` at guest serial 299.168508 s, then original libc rejects the advertised CPU baseline and PID1 exits 127; kernel panic. Sealed, authorized external stop at 16:52:34 UTC, raw −15. |
| `f393c24...` / `stock-desktop-expanded-01` | Started 16:40:54 UTC with lossless expanded CPIO. Natural exit 3 at 17:09:29 UTC, 1,258,106,569 retired / 157377 calls. Exact fingerprint matches original-loader PMINUB; no recorded `/init` marker, zero guest frames. |
| `0d04fe6...` / `stock-baseline-honest-01` | 18:10:00–18:10:02 UTC, exit 2 before guest instructions: supervisor preflight disk lock prevented the production backend from attaching. Preserved; separate retry used a fresh disk. |
| `0d04fe6...` / `stock-baseline-honest-02` | 18:17:31–18:21:43 UTC, actual unchanged kernel reports `Giving up, no FPU found and no math emulation present`. No `/init` or panic marker; identity-checked external stop −15. Last periodic 172,225,876 instructions, not an exact final count; zero guest frames. |

All six directories are under
`/srv/mirbi/memory/projects/p1-proshka-20261218/`. Preserve their separate
disks, plans, binaries and logs; never relaunch into an old run directory.
The [completed F3 packet](evidence/p1-stock-software-capture-20261218/README.md)
and [fingerprint packet](evidence/p1-stock-code-fingerprint-20261218/README.md)
retain original prefixes, full final logs and final input/disk hashes.

The actual 669 stop was at RIP `0x79336cf8b053`. Its complete 15-byte
fingerprint is
`6b142b614537986bd4f20fe9315d35d817164d36a554d806c9cfb9cd31d4b358`.
A read-only comparison across 45 original initrd ELF files and 2241
executable windows with page offset `0x53` finds one match: unchanged
`ld-linux-x86-64.so.2` at file/VA `0x26053`, `F3 48 0F 1E C8`, RDSSPQ RAX.
The ELF SHA256 is
`cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81`.
This establishes the code window within the documented search scope; no
secret seed, real guest register dump or debugger mapping was needed.
The old 5f stop remains an earlier candidate, not a retroactive byte read.

[The RDSSP fix](cet-disabled-rdssp.md) follows Intel's disabled-shadow-stack
no-operation semantics. The full destination and flags are preserved, CPUID
still hides CET and CR4.CET remains refused. Exact stock-loader before/after,
136 encodings/544 CPL+flag controls, native x86 oracle, diagnostic sanitizer
and reference/native Cortex-A57 tests pass, with independent review. This
fix is already in f393; do not patch guest glibc or reimplement the fix.

### Completed original f393 hosted run

The [new run packet](evidence/p1-stock-rdssp-capture-20261218/README.md) records
the exact build, all 349 exported source files, libraries, plan and initial
live process. Runner SHA256 is
`189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85`;
plan SHA256 is
`172c7560aa9a2da4bd86dc4f5e5bf6bb56e5ca13e55baac0273059d57d29c934`.
The supervisor is PID `1414228`, starttime `180264772`; the runner is PID
`1414534`, starttime `180268327`. These are recorded identities, not an
instruction to signal a PID without checking its current starttime/executable.

It uses a fresh RAW disk, 1536 MiB guest RAM, reference execution, 8e9 guest
instructions, 1.1m calls and a 7200-second outer deadline. The original kernel,
initrd and rootfs SHA256 values are pinned; the source and both completed
runs' mutable disks retain rootfs SHA256
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
The kernel targets `graphical.target`; a prompt does not trigger early stop.
One connected 1280x720 software scanout archives bounded RGBA frames.
The executable fingerprint remains enabled with seed/register redaction.

The [completed panic and expanded-run packet](evidence/p1-stock-isa-panic-20261218/README.md)
preserves the full result, both watchdog traces, two completed W+X checks,
original serial bytes, final disk hashes and identity-checked termination.
Result SHA256 is `46d6396339a25750b74a8d40214cf1152e37bc981bff85db4330eefddc118c1c`.
Raw −15 is external host termination after a guest fatal error, not an
unsupported instruction status. No guest frame was produced. Original libc
2.39-0ubuntu8.8 requires GNU ISA baseline (property value 1), not v2. Complete
FXSR/MMX/SSE/SSE2 support is not established by the current diagnostic subset;
do not advertise missing features merely to bypass this check.

### Completed expanded-initrd hosted comparison

`stock-desktop-expanded-01` retains the exact f393 runtime, original kernel and
fresh copy of the original logical rootfs. Only initrd container preparation
changes: original gzip-containing input SHA256 `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863`
becomes a 38792704-byte expanded boot buffer SHA256
`fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874`.
Both original CPIO archives, byte order and trailers are preserved. No guest
file is repacked or changed. Plan SHA256 is
`ed369fbe699e61a3622130560ca3afe0b68cffe63ec4146d13f4ff7d878fc007`.
Runner PID `1514449`, starttime `180591574`; supervisor PID `1510072`, starttime
`180587873`. Its 8e9/1.1m/7200-second bounds and one software scanout remain.
It received no signal when the original run was stopped. It later ended
naturally, exit 3, at 17:09:29 UTC. All three owned processes had exited when
its final result was archived. Preserve its own final disk and logs.

The [completed PMINUB packet](evidence/p1-stock-expanded-pminub-20261218/README.md)
contains final result SHA256
`1c2a5e50035d643c863c92d568c89416da3f96eee49cae80d729b8989fca0869`,
full runner/serial logs, original-versus-expanded argv and input comparisons.
The complete 15-byte fingerprint
`e33abc7b14b9563d7ed23210b836671c9bc572539cf11135bfe479d4e771dadb`
has one match among 45 original initrd ELF files / 2203 executable windows:
loader file/VA `0x28c05`, `66 0F DA 40 50`, PMINUB xmm0,[rax+0x50].
The runtime RIP was `0x0000701e590d9c05`. The printed memory address alone
was not assigned to a PMINUB page fault: a frozen original 28-byte loader
block reproduces the stale address of the preceding MOVDQA before the
unsupported PMINUB decoder calculates any operand.

The fix now runs that unchanged six-instruction block on 65 string inputs,
all 65536 unsigned byte pairs and 512 register/REX alias combinations.
Alignment, permission, MMIO, fetch truncation and #UD/#NM/#GP/#PF controls
pass. An independent native AMD64 oracle and static AArch64 USIR/native
qualification pass; a separate source/scope review found no blocker. These
are component results, not a new successful whole boot. Seeds and host RTC
were fresh, so the two completed runs are not deterministic performance
comparisons. No guest library or other guest file was modified.

The continuation now integrates qualified CX8/CMPXCHG8B, MMX transfers,
FX/MXCSR controls, MMX arithmetic/logic and compare/pack/unpack groups, the
masked SoftFloat foundation and opt-in masked SSE/SSE2 guest arithmetic.
The original-loader and combined
component tests remain explicit gates. Complete x87, MMX and SSE/SSE2 behavior
is still unfinished; individual opcode completion does not qualify a feature
bit. CX8 alone has been newly admitted. The historical diagnostic FPU override
is excluded from the completed honest-CPU control: its source freeze records
actual leaf-1 EDX `0000a170`. No glibc classifier or guest file is changed.
Every subsequent full attempt needs its own source/binary freeze and fresh
mutable disk. Neither completed f393 run acquires later fixes retroactively.

The [honest-CPU packet](evidence/p1-stock-honest-cpu-20261218/README.md) preserves
both the initial attach failure and the completed no-FPU refusal, the exact
supervisor lock-handoff fix, independent disk controls, full logs and unchanged
source/writable disk hashes. Its corrected observation records zero guest
frames: the initial unpublished derived summary had mistaken one capture
artifact for one frame. That artifact contains only an `open` event. Both the
initial summary and the explicit correction are retained with all raw bytes.
This establishes a concrete x87 dependency before `/init` with truthful CPUID;
portable ext80 and x87 instruction/state qualification are now the priority.
It is a hosted control and does not replace the physical S31 result below.

Read-only inspection of that exact rootfs confirms installed Plasma, KWin
Wayland and SDDM, the graphical default target, and existing automatic login
of user `p1` into `plasmawayland.desktop`. The image is prepared for the intended
session; this is not evidence that the session has executed. Continue through
root mounting, systemd, SDDM, actual guest composition and visible KDE.

## Current physical native runtime

The current full NVIDIA-presenter runtime is **v3 from f393**, not the earlier
37c build. It is 523488 bytes, SHA256
`1c4a1519a73cda93bf999d1f8debde4b51918b46579f44e81492257423a1a3f9`.
The addon is 4423652 bytes, SHA256
`c920d716bbc41fbc16ab30a0f3e76a622e5919f0458fe07ab533475d504b70ae`;
runtime manifest SHA256 is
`e57614660f7a26f4e74c00a8002a6e10abd5d6c2bac56724497bdf401a48d6cb`.
The 156-record qualification export verifies source cleanliness and all files,
with 69 recorded build/control commands; its SHA256 is
`704cea3ad2b38bac09a100a4e18e990f543482e62da570fe975b98ecd7ab633e`.
These are component/build results, with physical execution explicitly false.

The coordinator delivered and hash-verified the native binary on the Switch.
The separately recorded tiny physical GPU control ran at 15:41:58–15:41:59
UTC with a synthetic kernel and 64 MiB guest RAM: raw exit 3, 8 instructions,
one call, and a guest HLT. Its 129 stdout bytes contain 127 host diagnostic
bytes followed by the synthetic `cI` marker. It created/destroyed three GPU
contexts without failure. Its sole resource-zero presentation is a cleanup
blank; GPU commands and fences are zero. This demonstrates host presenter
initialization/cleanup and a tiny native CPU control, not guest rendering,
original Ubuntu execution or KDE. The exact raw prefix is SHA256
`8f05e62beb2b43b9311c7d43b3866b14dc0f6e1b818c2b85322f0796406ae068`.

The [paired Exoboot continuation](https://github.com/Garyu-tt/exoboot/blob/p1/continuation-20261218-proshka/docs/P1-CONTINUATION-20261218.md)
owns the physical preflight packet under
`docs/evidence/p1-stock-compressed-s31-20261218/preflight-01/`, fresh memory
admission, compressed-base delivery and subsequent S31 launch evidence.
Read that current queue before any physical action. Only the coordinator
operates USB/serial; preserve accepted slot A, common IPL and original inputs.

### Physical S31 final result

The coordinator started the complete original Ubuntu attempt at
**15:49:57 UTC / 17:49:57 Kyiv** on the unchanged Switch host boot
`6c5e1d11-b4f9-4e8d-8a87-6da2f8c8ebe6`. Sample directory:
`/run/p0/p1-proshka-s31-01/sample-31`. Its recorded supervisor was PID `14097`;
the actual native runner was PID `14550`, starttime `6181371`. Both exited;
these historical identifiers must not be used to signal a newly reused PID.

The final fresh memory gate passed with 8,552,448 bytes beyond all explicit
reserves. The compressed base is on read-only tmpfs; guest writes use a
separate bounded COW mount. The exact launcher, argv, source manifest,
admission result, process identities and bounded log prefixes were exported
in a 40,138-byte archive, SHA256
`7c7edc7395f1a945277bfcf9082d7c895e01ad6aa1ebd5839e76f42a04ed962f`.
This startup archive is retained alongside the complete final packet in
[Exoboot final-01](https://github.com/Garyu-tt/exoboot/tree/c0025404c273d72eb9968f1200db6b254f393011/docs/evidence/p1-stock-compressed-s31-20261218/final-01).
The original kernel passed both W+X checks and reached `/init`. Original glibc
then reported `CPU ISA level is lower than required`, followed by the init-exit
kernel panic. The coordinator's identity-checked SIGTERM ended the process;
raw 143 is an external-stop result, not a natural interpreter stop or timeout.
The device recorded 17:27:07 UTC; Windows receipt was 17:27:12.224282 UTC.
These are separate clocks.

Latest periodic retirement was 3,228,682,856 instructions and 396,954 calls.
There is no final=1 statistics record, so this is not an exact panic/final
instruction count. Serial output remained unchanged at 28,108 bytes, SHA256
`ae4dae743e3eb4931537b40850532d5158edf2e5b24a87f4f5ef44a882b8bc20`.
The one presenter event was a resource-zero cleanup clear, not a guest frame.

The final 866,786-byte snapshot has SHA256
`7ca30673f3d60e1773d30c61cc84b40814c7fd41c238520ab25f54e083e047c7`.
The complete 268,382,208-byte logical COW is also preserved as a 260,729-byte
gzip, decoded SHA256
`e0ff972dfd638fd0085bfb92a4f8dc8230a3a8a3643cab2f3aa49e5206361a71`.
The final verifier passes 123 seals and six resealed-copy negative controls,
including an independent check under Python -O. Original device files, S27,
slot A, common IPL and all failed attempts remain preserved.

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
