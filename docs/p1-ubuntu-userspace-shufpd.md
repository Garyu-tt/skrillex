# Stock Ubuntu loader continuation: legacy SHUFPD

Status on 2026-12-18: the diagnostic CPU now executes legacy SHUFPD with an XMM
or aligned m128 source. The unchanged Ubuntu loader block reproduces the missing
instruction before the fix and completes after it. Host USIR, AArch64 USIR/native,
and an independent native x86 instruction oracle pass. Full Ubuntu/KDE boot and
the exact live mapping of the original stop remain unproven by these tests.

## Observed stop and static attribution

The first hosted stock desktop run used source
`082cee6e39620f35600506287057b1b79be8e5d4`. It ended on 2026-12-18 at
09:12:36 UTC with exit code 3 after 2,310.69 seconds:

```text
stop=unsupported guest instruction rip=0000748ed995c2d0 retired=1877687104 opcode=66 memory=00007ffd5d735fa8 port=0000 calls=231143
```

The host RNG seed correctly kept operand/register dumps suppressed. No seed or
guest register dump was recovered for this investigation. The original source
disk remained unchanged. This run had zero connected scanouts and did not meet
desktop acceptance; its result must not be presented as a completed GUI boot.

The original initrd was extracted into a new investigation directory without
modifying its input. Searching executable ELF segments for page offset `0x2d0`
and prefix byte `66` found several candidates. The stock loader has
`66 0f c6 ca 01` at file/virtual offset `0x1e2d0`:
`shufpd xmm1,xmm2,1`. Its other matching offsets are MOVDQA forms already covered
by the diagnostic implementation. Other libraries also have matching offsets,
so this is a strong candidate, not a unique live attribution.

| Original artifact | SHA256 |
| --- | --- |
| `initrd.img-6.8.0-151-generic` | `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863` |
| `ld-linux-x86-64.so.2` | `cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81` |
| 192-byte loader block `[0x1e292,0x1e352)` | `187c2058add1d7bbcac3cd226b4516803e9d6004c9c40ced9b315e0242c49a20` |

The regression embeds all 29 original instructions in that auxiliary-vector
publication block. It relocates the load address and supplies synthetic stack and
auxv data. Before the fix, nine instructions complete and execution stops exactly
on SHUFPD. After the fix, all 29 complete and the expected GPRs, XMM state, flags
and memory stores match an independent oracle. The guest loader, kernel, initrd
and libraries were not patched to obtain this result.

## Implementation and architectural boundary

The mandatory `66` prefix selects legacy SHUFPD. Destination and source register
extension use REX.R/B; REX.W does not change the 64-bit lanes. Immediate bit 0
chooses the old destination qword for the low half, and bit 1 chooses the source
qword for the high half. Bits 7:2 are ignored. Both old operands are copied before
committing the destination, including self-source, without host floating-point
operations or changes to MXCSR. These semantics follow the SHUFPD entry in the
[Intel instruction reference, volume 2B](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf).

The memory form uses the existing effective-address decoder, including SIB and
signed RIP-relative displacement. The trailing immediate is included in the
RIP-relative next-PC calculation. It stages the full 16-byte source read and
commits XMM only on success. Legacy 16-byte alignment, SIMD enable/task-switched
fault priority, page permissions and fail-closed backing checks use the existing
SIMD transaction path. An independent native x86 oracle confirms alignment and
bitwise lane semantics.

This remains behind `SKR_DIAGNOSTIC_TRACK_OS_XMM`. The default profile still
refuses the diagnostic forms and does not advertise SSE/SSE2. Existing rejection
of VEX/EVEX, segmented/address-size-override forms, duplicate prefixes and SHUFPS
memory forms is unchanged. The existing noncanonical operand boundary is tested
but is not a claim of complete architectural fault delivery or complete SSE2.

## Reproducible validation

```sh
make -j2 build/x64-system-sse-move build/x64-system-sse-move-default
build/x64-system-sse-move
build/x64-system-sse-move-default

make -j2 build/aarch64/x64-system-sse-move build/aarch64/x64-system-sse-move-default
qemu-aarch64 build/aarch64/x64-system-sse-move
qemu-aarch64 build/aarch64/x64-system-sse-move-default
```

The diagnostic suite includes 3,072 register cases and 1,024 memory cases. It
checks all register pairs and low-bit selections; all 256 immediate values;
self-source; ignored REX bits; NaN/negative-zero payload preservation; SIB and
forward/backward RIP-relative memory; aligned page ends; readonly memory;
permission, MMIO, unmapped and short-backing failures; fault atomicity; controls;
alignment precedence; and truncated instruction fetch. Existing Alpine/OpenSSL
regressions also run in the same suite.

The AArch64 run used the existing WSL Ubuntu toolchain, GCC 15.2.0 and
qemu-aarch64 10.2.1. It reports both USIR and native AArch64 PASS; default refusal
also passes. This tests the generated AArch64 path under QEMU user emulation,
not execution on the physical Switch. No packages were installed.

For a causal before/after control, copy the new regression source into a separate
archive of base `438e188c5f18d78c90974e969407e9027626b973`, build its diagnostic
target and run with core dumps disabled. It fails in `verify_ubuntu_loader_block`
at relocated RIP `0x4a82d0`, before executing any instruction in the second
20-instruction slice. The recorded failing run has exit code -6 (assertion),
with `unsupported guest instruction`, zero retired instructions in that slice.
That base has the same frozen source tree as
`a578f58150ab0d2fff54311e8d6b8ac68328def0`.

Evidence, source hashes and raw build/test outputs are preserved under
[`evidence/p1-ubuntu-shufpd-20261218`](evidence/p1-ubuntu-shufpd-20261218/README.md).
The independent review found no blocking issue. Its native x86 oracle passes
1,536 lane/payload controls, four aligned controls and 60 expected unaligned
SIGSEGV controls. Its compact generator recreates the exact reviewed C source.

## Continuation queue and rollback

1. Integrate this commit with the frame receiver and the separately reviewed CPU
   cache work, then run the original stock guest inputs through the owned hosted
   runner. Preserve the first actual stop and scanout/serial evidence. Confirm
   passage beyond the old stop; do not infer acceptance from the isolated block.
2. If a further unsupported opcode appears, attribute executable bytes without
   exposing host-seeded RNG state, reduce it to an original-binary fixture and
   fix the implementation. Keep the guest distribution unmodified.
3. Continue to systemd, a visible graphical session and KDE before claiming P1;
   distinguish software renderer controls from subsequent physical acceleration.

The change is confined to the gated decoder/executor, tests and evidence. Revert
the SHUFPD commit to return to the frozen v2 behavior. Original guest images and
the original failed-run artifacts remain available for replay.
