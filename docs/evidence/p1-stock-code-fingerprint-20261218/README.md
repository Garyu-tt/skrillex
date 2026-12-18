# Original Ubuntu: live code-fingerprint run

Status: **RUNNING, NOT ACCEPTED**. Guest started 2026-12-18T15:05:02Z.
This initial packet was sampled 2026-12-18T15:06:04Z; runner-prefix.log is
only that prefix. One connected software scanout and the existing RNG
redaction are visible in it. There are no guest frame or KDE acceptance claims.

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
The ongoing output and eventual result are under `run-01/`; scanout output is
under `capture/`. Check the live result before describing a later outcome.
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

Retain the natural stop, fault fingerprint and final hashes. Compare a nonempty
fingerprint against original executable ELF segments and known page offset;
report ambiguity if multiple mappings match. If execution continues, collect
userspace, graphical-target and actual scanout frames. Only a reproducible
visible KDE session can establish desktop acceptance; software llvmpipe output
cannot establish Tegra acceleration.
