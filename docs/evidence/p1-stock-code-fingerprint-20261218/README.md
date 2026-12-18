# Original Ubuntu: fingerprinted RDSSPQ stop

Status: **NATURAL UNSUPPORTED-INSTRUCTION STOP, DESKTOP NOT ACCEPTED**.
Guest execution ran from 2026-12-18T15:05:02Z to 15:44:57Z, elapsed
2395.4129335270263 seconds, and returned 3 without a supervisor stop.
The initial 15:06:04Z snapshot remains preserved as prefix files; full final
logs, result, artifact hashes and static-code attribution have been added.
The run had one connected software scanout, zero GPU commands and zero frames.
The initial `progress.json` bytes are retained as `run-01/progress-initial.json`;
the unchanged `prefix-snapshot.json` describes their original source filename.
The current `run-01/progress.json` is the final progress sample.

## Confirmed executable window

```text
stop=unsupported guest instruction rip=000079336cf8b053 retired=1862758333 opcode=f3 memory=00007ffe268e7508 port=0000 calls=229321
guest-code-fingerprint version=1 rip=000079336cf8b053 window=15 length=15 complete=1 sha256=6b142b614537986bd4f20fe9315d35d817164d36a554d806c9cfb9cd31d4b358
```

All 15 executable bytes match the unchanged initrd loader
`usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2`, ELF SHA256
`cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81`,
at file/virtual offset `0x26053`. Its instruction is `F3 48 0F 1E C8`,
`RDSSPQ RAX`. The read-only static search compared 2241 complete executable
windows across 45 original initrd ELF files at page offset `0x53` and found
one match, with no search errors. The inferred load bias is `0x79336cf65000`.
The script, full inventory and exact attribution are under `analysis/`.
This establishes code-window identity within that stated search scope;
process mapping metadata and rootfs-wide uniqueness were not inspected.

The reported `memory` field is not evidence that RDSSPQ has a memory operand.
The [Intel instruction description](https://intel.github.io/SDM/instruction/RDSSPD-RDSSPQ.html)
specifies no destination write when shadow stacks are disabled. The existing
CPUID/CR4 contract keeps them disabled. The already qualified translator fix
preserves the full register and flags, including nominal r32 high halves;
see [the RDSSP qualification](../../cet-disabled-rdssp.md). This run stayed
frozen without that fix until its natural stop. No secret seed or real guest
register dump was used to identify the instruction.

## Final evidence

| Artifact | SHA256 |
| --- | --- |
| `run-01/result.json` | `5354295575d755d0e8f546737fb4fcda2c5c01bc6415edfdfc8b477dbe1f99ce` |
| `run-01/runner.log` | `5df1b98fd0a168c3c2ac8f6a642e36a511d22d2f302c38a2ae01d3fc30ab44ed` |
| `run-01/serial.log` | `7359fd42aaffa8931ee341af949220af1d3f4467dadd7f65afdca163fb3ff90a` |

The original source disk identity and SHA256 are unchanged. The mutable disk
also retains original SHA256
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`:
the guest read 12288 bytes and wrote zero. GPU contexts closed successfully;
no fences, commands or frames were produced. No systemd/desktop markers were
observed by the supervisor. Fresh host entropy means the retirement count is
not a paired performance comparison with the preceding run.

## Frozen identity

| Item | Value |
| --- | --- |
| Source commit | `669e8794244d4a866494cceac4586bd5105a9c0b` |
| Source tree | `16d9ada8e6370d6f64acf3cd99b24a4feca0ae31` |
| Runner SHA256 | `ab720dbff5beeeefd954fdd53fe538b006afa54e2b7dafd13be8b9219fad9d4d` |
| Plan SHA256 | `8815ec61b76a067790dba0f51a350e093e266f013ee073a5c021d3c9fc557c3f` |
| Source archive SHA256 | `7e74321cc10097bd57be41e1ae9daf72360528796e36c4636b288b5ad262e6f8` |
| Runtime package SHA256 | `7509f658b1472a6d2b5095919dd573671c82e295166dd9b537485953b911507a` |
| Supervisor PID / starttime | `1333387` / `180012918` |
| Runner PID / starttime | `1333720` / `180016341` |

VM directory:
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-fingerprint-01`.
The completed output and result are under `run-01/`; scanout events are
under `capture/`. This run must not be restarted or reused.
Process identities are historical evidence; verify starttime and executable
before any later process operation.

## Purpose and bounds

The preceding frozen 5f capture stopped naturally on prefix F3 at
RIP 0x76d1dcaf0053 after 1,876,976,031 instructions, with zero GPU commands and
frames. Its full logs, final image hashes and a qualified static ld.so candidate
are preserved in the adjacent p1-stock-software-capture-20261218 packet.
This new run adds `--code-fingerprint` from 669e879 to identify the actual
executable byte window if another unsupported instruction is reached.
The digest covers up to 15 executable RAM bytes; it is not a decoded instruction
length. Default seed/register redaction remains enabled. No seed was retained
or reused, so this is a fresh entropy/ASLR run.

The original kernel, initrd and root filesystem are unchanged. A new mutable
RAW copy has a distinct inode and the original SHA256
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
The prior runs were not overwritten. Source export contains 339 files from the
exact revision, with local post-build and remote hash verification. Preserved
libvirglrenderer, libslirp, libzstd and the old Mesa closure are fully pinned.
This frozen run does not include the later compressed backend or early-free
change; those can be compared in a separate run.

Settings remain reference execution, 1536 MiB guest RAM, host RNG/RTC, original
root UUID, `systemd.unit=graphical.target`, `software-rgba:1280x720:120`, and
one scanout. Bounds are 8e9 retired instructions, 1.1m calls, 7200 seconds plus 5s
termination grace, 6 GiB RLIMIT_AS, zero core size, nice +10 and 256 MiB per log.
The supervisor continues beyond shell/systemd markers. A fresh FIFO receives
no injected commands. Physical Switch, COM and hardware acceleration are
outside this hosted run.

## Reproduction and follow-up

Build recipe, compiler/dependency flags, source manifest, immutable plan,
preparation scripts and exact process argv are included. A no-argument CLI
load control returned the expected usage exit 2 and confirmed the fingerprint
option; it did not execute a guest. Plan generation and supervisor validation
then checked every pinned input before launching the full guest. Use a new
directory, new disk and newly hashed plan to repeat; existing paths are refused.

The next full stock run uses exact source `f393c2468a791dbaf3c8d740eebcc2539623e246`
with the disabled-CET RDSSP fix, a fresh mutable disk and the same original
guest inputs. It started at 15:47:02Z after the preceding runner ended; see
[the next run packet](../p1-stock-rdssp-capture-20261218/README.md).
Continue following userspace, graphical-target and actual scanout frames.
Only a reproducible visible KDE session can establish desktop acceptance;
software llvmpipe output cannot establish Tegra acceleration.
