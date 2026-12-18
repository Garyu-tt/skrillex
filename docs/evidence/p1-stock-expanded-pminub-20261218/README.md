# Original Ubuntu loader: expanded-initrd natural PMINUB stop

The second hosted run ended naturally at **2026-12-18 17:09:29 UTC**, exit3,
with **1,258,106,569 guest instructions /157,377 replay calls**. It did not
reach a recorded `/init` marker or a graphical desktop. The runner reported
an unsupported guest instruction, and the opt-in code fingerprint identifies
an original Ubuntu loader PMINUB instruction. This packet preserves the full
final logs and the original-versus-expanded input distinction.

## Exact frozen run

| Item | Value |
| --- | --- |
| Source | `f393c2468a791dbaf3c8d740eebcc2539623e246` |
| Source tree | `a3a37993b2203f63f440b75341591e6fed73adf5` |
| Hosted binary SHA256 | `189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85` |
| Plan SHA256 | `ed369fbe699e61a3622130560ca3afe0b68cffe63ec4146d13f4ff7d878fc007` |
| Final result SHA256 | `1c2a5e50035d643c863c92d568c89416da3f96eee49cae80d729b8989fca0869` |
| Runner | PID1514449, starttime180591574; supervisor1510072/start180587873 |
| Start | 2026-12-18 16:40:54 UTC |
| Stop | RIP`0x0000701e590d9c05`, first opcode`66`, natural exit3 |
| Budget | 8e9 instructions, 1.1m calls, 7200 seconds, guest1536MiB |
| Host bounds | RLIMIT_AS6GiB, CORE0, nice10; one connected software scanout |
| Display | `software-rgba:1280x720:120`; frames0, VirGL guest commands0 |

VM files remain in
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01`.
The checked collector output is
`.../stock-finish-collector-01/final-f393-expanded`.
Its23904-byte final tar has SHA256
`71024f28f2c54fe1bc3029e8610acf5bd2534d08008f9daa1d014a999c6334c3`.
The expanded final report, full runner/serial logs, original NUL-separated
argv, startup identities, process maps and capture event log are under
`final/`. No process was signalled for this run.

## Static attribution and operand-fault boundary

The complete15-byte executable fingerprint is
`e33abc7b14b9563d7ed23210b836671c9bc572539cf11135bfe479d4e771dadb`.
The read-only scanner compared **45 original initrd ELF files and2203
file-backed executable windows** with virtual page offset`0xc05`. Exactly
one match occurred in that inventory: `ld-linux-x86-64.so.2`, ELF SHA256
`cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81`,
file/virtual offset`0x28c05`. The inferred page-aligned load bias is
`0x0000701e590b1000`. The inventory and matching conditions are preserved in
`analysis/static-fingerprint-matches.json`; this is not a claim about every
possible ELF outside that inventory.

The original bytes are `66 0f da 40 50`, **PMINUB xmm0,[rax+0x50]**. The next
two instructions are PMINUB at displacements0x60 and0x70. The window contains
three instructions; its15-byte length is not a decoded instruction length.
No register or seed contents were exposed by the fingerprint.

The printed memory address`0x00007fff6e542000` alone does not establish a
PMINUB page fault. Frozen f393 has no PMINUB decoder/executor. The unchanged
28-byte loader fragment at`0x28c00..0x28c1c` reproduces the failure after
one successful MOVDQA, before PMINUB has calculated its operand address.
The generic report still contains the MOVDQA address. The before fixture
asserts this behavior on65 inputs. After the fix, the same six instructions
retire and produce the expected zero-byte mask on all65 inputs. The guest
process identity is not inferred from the loader window.

Distinct focused controls exercise aligned last16bytes of a page with the
next page absent, an aligned absent/supervisor page, refused MMIO,
noncanonical operands, and unaligned spans across a boundary. Native AMD64
controls distinguish alignment #GP from a real inaccessible-page #PF. The
patch preserves the existing translation/fault path; it does not suppress a
guest page fault.

## Original versus expanded inputs

The original gzip-container run is a different completed run: its final
result is copied under`original-control/` with the exact argv and runner
identity. It reached `/init`, reported the libc baseline ISA-level failure,
and panicked. The owner then terminated its supervisor through a verified
PID/start identity; that termination was **not a natural unsupported stop**.
The full earlier incident is documented in
`../p1-stock-isa-panic-20261218/` (commitb1b8050, integrated asaf93888).

Both runs used the identical frozen source/tree/binary, original kernel
SHA256`fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be`
and original3GiB rootfs
SHA256`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
Each had its own mutable disk. Both final disks still matched that hash.
Neither run injected shell commands or altered guest libraries.

The sole content change in the boot inputs was offline, lossless gzip
expansion of the initrd container. Original19657493-byte initrd SHA256:
`6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863`.
Expanded38792704-byte boot artifact SHA256:
`fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874`.
The original early11561984-byte prefix remains byte-identical; the gzip
suffix expands to27230720 bytes. Both CPIO archives retain their exact
headers, file payloads, ordering and trailers. The manifest in the final
report records each archive digest and zero inserted inter-archive bytes.
This changes loader preparation, not guest files.

`analysis/attribution.json` explicitly compares argv and environment.
Only runtime/capture/mutable-disk paths and the initrd pathname differ in
argv; LD_LIBRARY_PATH changes its isolated runtime prefix. Both fresh host
random seeds and host RTC reads remain nondeterministic. Different retired
counts or elapsed times are not presented as an equivalence or performance
measurement. The original boot goal and all stop limits remained intact.

## Implementation and qualification

Implementation commit: `11c50ef473c336055ffe8b6e4a7be67854021330`.

The diagnostic System-mode decoder now accepts legacy66 0F DA register and
m128 forms, all16 XMM registers, aliasing and ordinary REX prefixes including
ignored REX.W. It computes the unsigned minimum independently in16 byte
lanes. Register flags, x87 state and MXCSR remain unchanged. Memory forms
reuse existing RAM-only staged reads, access permissions and16-byte
alignment faults. #UD from EM/OSFXSR precedes #NM from TS; both precede data
access. New enum values are appended and explicitly classified, so unrelated
MMX/FX additions cannot widen an old numeric range accidentally.

No CPUID feature bit was enabled. The default profile and unprefixed MMX,
VEX/EVEX, additional segment/address prefixes retain their existing scope.
Unimplemented prefix combinations are not declared architecturally invalid.
The prepared API still excludes RFLAGS.AC; no new #AC delivery is claimed.
The known libc baseline contract failure remains a separate blocker.

Checked results:

- Before: original28-byte stock block,65 inputs; exact one-retirement
  unsupported stop and preceding-load address reproduced.
- After: same block,65 inputs; all65536 unsigned input byte-pairs;
  512 register/REX combinations including aliases; extended SIB/RIP memory
  operands; truncation, permissions, MMIO, alignment and fault delivery.
- Native AMD EPYC9V74 oracle:16384 vector cases covering register, memory,
  REX.W and self-alias; RFLAGS/MXCSR unchanged; two aligned loads,
  fifteen unaligned #GP controls and one inaccessible-page #PF.
- Static AArch64 GCC15.2/QEMU10.2.1: identical test fixtures pass in USIR
  reference and native AArch64 execution modes, plus default-profile refusal.
  Cross-built source hashes match the frozen local source.

The tests are meaningful instruction/block regressions, not a KDE acceptance
run. ARM qualification uses QEMU on the existing WSL installation; it is not
physical Switch execution. No new system dependency was installed.

The first before-build attempt exposed unused test-only declarations under
`SKR_PMINUB_BEFORE`; both failed diagnostics and the corrected successful
build log are retained. The first detached Windows launch produced no
Linux process or result; direct foreground WSL qualification then completed
successfully. An independent read-only review of the decoder, executor, enum, test and
README found no blocker; its exact source hashes and scope are under`review/`.
No additional tests were represented as independently rerun. No production
code was changed after the qualified patch snapshot. The standalone native oracle uses declared memory outputs and
restores no SIMD data beyond its ABI-clobbered XMM0/XMM1 operands.

Primary semantics:
[Intel PMINUB/PMINUW](https://intel.github.io/SDM/instruction/PMINUB-PMINUW.html)
defines unsigned lane minima, aligned legacy m128 and Type4 exception
conditions. The independently executed oracle supplies the observed AMD64
results in this packet.

## Reproduction

Run `python3 docs/evidence/p1-stock-expanded-pminub-20261218/verify_evidence.py`
to verify all recorded artifacts, window/source-block hashes, final run
identities, source snapshots and original-versus-expanded invariants.
An optional `--loader` path checks the full immutable original ELF digest
and its exact instruction/block bytes.

Build and run `build/x64-pminub` and `build/x64-pminub-default` with Make.
The corresponding static targets are `build/aarch64/x64-pminub` and
`build/aarch64/x64-pminub-default`; the saved WSL driver records its full
commands/tool versions and source receipt. For the before fixture, compile
`tests/x64_pminub_regression.c` plus its included fixture against frozen
f393 sources with `SKR_DIAGNOSTIC_TRACK_OS_XMM` and `SKR_PMINUB_BEFORE`.
The exact before-build command is saved in qualification logs.

Full run preparation/scripts and immutable artifact manifests remain in
`../p1-stock-isa-panic-20261218/expanded/`. Reproduction requires fresh output
paths and a fresh mutable disk; the completed runs must remain immutable.
The next full boot must use a separately frozen, qualified integrated CPU
contract. No speculative KDE success or accelerated rendering is asserted.
