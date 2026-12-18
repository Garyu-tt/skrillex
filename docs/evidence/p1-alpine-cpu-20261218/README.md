# Observed Alpine userspace translation fixes — 18 December 2026

This packet records six incremental translator fixes after the SYSRET correction
in [Skrillex PR #1683](https://github.com/Garyu-tt/skrillex/pull/1683).
The original Alpine 3.25.1 x86_64 musl, BusyBox, apk and OpenSSL binaries are
unchanged. The reference replay now reaches `apk --version` and
`apk --no-network info`, both returning zero and listing the 16 installed base
packages. With source `12c7a275390532962ce67cfb9d9f23323a147872`, the unchanged
original dynamic BusyBox also reaches the `skrillex-alpine#` prompt. The owned
reference process is deliberately stopped only after all ordered completion
markers; this is a completed local userspace diagnostic gate.

**These are diagnostic-kernel results, not stock-distribution or P1 acceptance.**
The historical integration runs use custom `6.12.117-skrillex-p1`. A separate
unmodified distribution-kernel qualification is required. This packet does not
claim guest networking, package downloads, Wayland, KDE, guest GPU acceleration
or physical execution of these new CPU builds.

## Root causes and bounded changes

| Source commit | Instruction | Change and relevant boundaries |
|---|---|---|
| `8eb31b3` | `MOVHLPS`, related `MOVLPS` | Register high 64 bits move into destination low 64 bits while preserving its high half. The memory form stages exactly eight bytes and preserves the high half. |
| `b1a4b58` | `PADDQ` | Two independent unsigned 64-bit additions with modulo wraparound; both inputs are read before destination commit. Memory operands remain outside this subset. |
| `a6b32be` | `SHUFPS`, immediate `PSLLD`/`PSRLD` | Four selector fields use old destination/source lanes, including aliasing. Dword shifts operate independently; counts at least 32 produce zero. SHUFPS was an actual stop; shifts were established from the original ELF fall-through bytes. |
| `dd695d8` | `MOVD` XMM to GPR | Extracts the low 32 bits and zero-extends the entire destination GPR. Existing REX.W `MOVQ` behavior is preserved. |
| `80f7f74` | Exact `F3 C3` REP RET | Both the system decoder and flat application decoder use their existing ordinary near-return operation. The system path pops once, preserves RCX and flags, and retains precise stack-read/canonical-target checks. Unrelated REP forms retain their prior handling. |
| `12c7a27` | `MOVAPS` memory load | Stages an aligned 16-byte read and commits the complete XMM only after validation. The existing alignment #GP, #UD/#NM controls and memory fault policy are reused. Register MOVAPS, MOVAPD, VEX and other unimplemented prefix forms remain unavailable. |

The SIMD additions stay within the existing `SKR_DIAGNOSTIC_TRACK_OS_XMM`
execution profile. No CPUID SSE/SSE2 capability bits are enabled. REP RET uses
the generic near-return implementation in both profiles. No physical-platform
code, guest binary, kernel instruction stream or guest driver is patched.

## Actual reference replay progression

All Alpine03 entries below use the same preserved image and diagnostic kernel.
Exit 3 means the reference engine encountered an unsupported instruction; it
does not mean the requested shell session completed.

| Runtime | Observed boundary | Retired instructions | Evidence |
|---|---|---:|---|
| `e190f7f` | `0f12d0`, MOVHLPS, RIP `0x7f52013a42d2` | 272,759,987 | `integration/e190-movhlps` |
| `8eb31b3` | MOVHLPS passes; five instructions later `660fd4c8`, PADDQ, RIP `0x7f52013a42ec` | 272,759,992 | `integration/8eb-paddq` |
| `e190f7f`, block05 | VirtIO block enumeration, ext4 read-only mount and 197-byte read pass; first unmount stops at `0fc6c200`, SHUFPS | 276,914,385 | `integration/e190-block-shufps` |
| `a6b32be` | Vector continuation passes; `660f7ec0`, MOVD, RIP `0x7f5200ee941d` | 274,703,925 | `integration/a6-movd` |
| `dd695d8` | MOVD passes; 21 instructions later `f3c3`, REP RET, RIP `0x7f5200ee94c2` | 274,703,946 | `integration/dd-rep-ret` |
| `80f7f74` | REP RET passes; apk version and installed-package queries exit 0. Shell startup stops at `0f2805cc410500`, MOVAPS, RIP `0x5572771fdf2d` | 297,745,869 | `integration/80f-apk-pass-movaps` |
| `12c7a27` | MOVAPS passes; all local userspace markers and the original dynamic BusyBox shell prompt appear | Completion stop | `integration/12c-local-userspace-pass` |

The final `12c7a27` run completed in 265.107428 seconds. Raw subprocess status
`-15` records deliberate SIGTERM after completion, not a crash or a wall-limit
timeout. Its UART is 7,145 bytes, SHA256
`83b0cec96ed450b01944a7d44d67cddcafdb2afe8a365ef350267ad15b25fef2`.
The prompt proves dynamic shell startup; this particular hosted launcher sends
no guest input commands and does not qualify network or desktop interaction.

The apk package-index cache warnings in the UART log are preserved. The command
uses `--no-network`: listing already installed packages does not qualify network
access, repository-index retrieval, HTTPS or package installation.

The separate block lane subsequently passed ext4 write, sync, remount and
610-byte read/hash checks on the vector-fixed runtime, with independent host
filesystem verification. Its full write evidence belongs to
[Exoboot's P1 VirtIO block packet](https://github.com/Garyu-tt/exoboot/tree/d1e731ca9aab1f0296ba819682fc17f3de801a72/docs/evidence/p1-virtio-blk-20261218);
the read-only predecessor stop copied here establishes the actual SHUFPS input.

## Original inputs and witness precision

`inputs/download.json` records the official Alpine archive and checksum URLs.
The archive is 3,722,961 bytes with SHA256
`b1382140c8e6c1b83d2aa7a1e2f1ea96d049110e9e75f79ea64af63ec0fa5a53`.
The publisher's SHA256 was checked; no signature verification is claimed.

`inputs/preservation-verification.json` records an independent tar-versus-newc
comparison of all 520 original members, including regular bytes, symlinks,
modes, owners and timestamps. The diagnostic init/device overlay is explicitly
listed. Alpine03 initramfs SHA256 is
`fed56e62acb742b060c80f5347e5c50e6cde0516bc6b104e7f9932787d0032b2`;
diagnostic kernel SHA256 is
`de3590204d4c20df8b56aed4d4d01b9aa2d83bc467e250d3e59d770a383d0e59`.

The musl MOVHLPS and SHUFPS contexts uniquely match the pinned loader bytes.
The OpenSSL MOVD/REP RET context also exists in `legacy.so`; attribution to
`libcrypto.so.3` is an inference from execution context and the matching
initializer, because guest mappings were not separately captured. The REP RET
return slot was not logged; its regression explicitly labels the target and
page-table setup as scaffolding.

The BusyBox MOVAPS context uniquely matches original `/bin/busybox` offset
`0x4cf2d`, SHA256
`3ea1250fe9c1b8f11a9e5ca133d0c1b7820d0247566787d6c91ec02a8c19c21b`.
The seven-byte instruction computes
`0x5572771fdf2d + 7 + 0x541cc = 0x557277252100`, aligned to 16 bytes.
The original read-only ELF constant at offset/VA `0xa1100` contains sixteen
`02` bytes. Captured RIP, RSP, RCX, RFLAGS and XMM0 seed the regression; other
registers, descriptors and CR0/CR4 values are explicitly test scaffolding.

## Regression evidence

Each instruction fix has a failing predecessor test and a passing corrected
test. `regressions/` preserves exit status, raw output, build commands and
available binary/test hashes. The final REP RET and MOVAPS predecessor logs
are used; earlier fixture-development failures remain in task scratch rather
than being presented as translator results.

The SIMD suite covers register aliasing and extended registers, lane selectors,
shift limits, operand widths, page protection, read-only loads, MMIO refusal,
truncated fetches, unchanged flags and unaffected vector state. MOVAPS checks
all 16 XMM destinations at CPL0/CPL3, extended SIB addressing, the last aligned
16 bytes before an unmapped page, all misalignments 1–15, alignment before
operand access, and #UD before #NM before alignment/memory access. These tests
also retain the existing noncanonical operand boundary. The default profile
continues to reject diagnostic-only SIMD forms.

REP RET additionally covers RCX zero/nonzero/max, ZF/DF combinations, a split
read-only return slot, missing/protected/MMIO stack pages, noncanonical return
targets, repair-and-retry, instruction-fetch faults and unrelated prefix
refusals. Neither a partial stack pop nor an early destination update is
accepted on failure.

The exact final source built as hosted `ld16-reference` is
`12c7a275390532962ce67cfb9d9f23323a147872`, tree
`29ffce86a9e858b3d9eb9bb30f0de04233fb0e30`. Its 1,064,288-byte binary SHA256 is
`3c4b575409fa6b5c1c1085a3fa89c3b1080678830a6a76263079ecdbe4c950a0`.
The static AArch64 candidate is 927,072 bytes, SHA256
`ded18134789a6906cbdbab64718d4b67a54c2307e63c9142b8b340c168930197`.
Native tests run under `qemu-aarch64 -cpu cortex-a57`; the diagnostic suite
executes both reference and emitted AArch64 paths. This is native-code
qualification under QEMU, not execution on the Switch.

`builds/hosted` and `builds/native` retain all intermediate build receipts and
raw logs. `builds/native-scripts` records the isolated laptop workflow; it
asserts that the pre-existing checkout remains unchanged. The final hosted
build uses `source-r2`, a full local-protocol clone: an initial shared clone
hit Git's nested-alternates limit before compilation. No old checkout or
accepted binary was modified to resolve this build-environment issue.

## Reproduction

`source-mapping.json` gives exact local-to-published commit and tree mappings.
The equivalent published final source is
`a049863396533b3d251fd5596611cedbce329df8`; documentation is committed separately.
Check out that source in an isolated worktree, then build and run:

```sh
make -j2 build/x64-system-sse-move build/x64-system-sse-move-default build/x64-system-stack
build/x64-system-sse-move
build/x64-system-sse-move-default
build/x64-system-stack
make -j2 CROSS_CC=aarch64-linux-gnu-gcc build/aarch64/ld16-fixed-replay build/aarch64/x64-system-sse-move build/aarch64/x64-system-sse-move-default
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-sse-move
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-sse-move-default
```

For a predecessor check, extract the appropriate previous commit into another
isolated directory and copy only the regression file from the fixing commit
before rebuilding. The final MOVAPS regression on `80f7f74` stops at its exact
captured RIP with zero retired instructions; on `12c7a27` it completes.

The actual hosted replay commands and launchers are under `integration/`.
Use the pinned original initramfs and kernel, preserve serial logs as bytes,
and retain the wall-time/resource bounds. This historical diagnostic command
does not replace the required unmodified-distribution-kernel gate.

## Architectural sources

The implementations follow the instruction semantics in the original vendor
documentation, including aligned-memory exceptions and ordinary return
behavior. They do not infer instruction effects from the expected shell output.

- [Intel SDM: MOVHLPS/MOVLPS](https://cdrdv2-public.intel.com/858447/253667-088-sdm-vol-2b.pdf#page=81).
- [Intel SDM: PADDQ](https://cdrdv2-public.intel.com/671110/325383-sdm-vol-2abcd.pdf#page=946).
- [Intel SDM: SHUFPS](https://cdrdv2-public.intel.com/671200/325462-sdm-vol-1-2abcd-3abcd.pdf#page=1869) and [PSLLD](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf#page=1174).
- [Intel PSRLD description](https://intel.github.io/SDM/instruction/PSRLW-PSRLD-PSRLQ.html) and [MOVD/MOVQ](https://intel.github.io/SDM/instruction/MOVD-MOVQ.html).
- [Intel SDM: MOVAPS, including 16-byte alignment](https://cdrdv2-public.intel.com/858447/253667-088-sdm-vol-2b.pdf#page=49).
- AMD optimization manual 25112, revision 3.06, section 6.2: F3 C3 is functionally equivalent to C3; [original AMD document mirrored by CTU](https://kmlinux.fjfi.cvut.cz/~culikzde/amd/25112.PDF#page=144).

The accepted S27/S28 recovery artifacts and existing P0 branch remain intact.
No merge or physical deployment is part of this source/evidence publication.
