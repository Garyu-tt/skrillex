# CPU boundaries reached by the unchanged Alpine network probe

This packet preserves two actual executions of the same Alpine image 06 and
diagnostic Linux kernel. These runs qualify translator behavior and virtual
network transport. They do not qualify a stock distribution kernel, completed
HTTPS/package installation, KDE or physical guest graphics.

## CLC: checksum carry initialization

`dhcp-clc-stop` is the original run on integrated source `94b39f5`. Standard
VirtIO-net DHCP succeeded, then the kernel stopped on the single-byte `F8`
instruction at `ffffffff812dd1d8`, `csum_partial_copy_generic+0xc8`. The original
vmlinux SHA256 is
`3a845ec188afe6bf5a759a1a97b9609039552ec242bd41c355175db021dbaca7`.
The recorded continuation is `CLC; NOP; MOV [RDI],RBX; ADC RBX,RAX`.

CPU commit `2fce4f3071c74c81120d714a4cbe41726c334257` implements bare CLC in
the generic decoder/lifter by setting carry to zero and marking only carry
defined. No guest file, CPUID bit or prefix handling was changed. The new
regression exercises all 16,384 combinations of seven input flag values and
definedness masks, CPL0/CPL3, the actual high-address kernel witness, carry into
the following ADC, a final-byte instruction fetch and rejected prefix forms.
Its test memory and additional arithmetic operand are explicitly scaffolding.
See [Intel's CLC definition](https://intel.github.io/SDM/instruction/CLC.html).

`clc-host` contains successful carry/lifter logs and the negative control: the
same new test fails with the preceding decoder at its first bare CLC decode.
`clc-arm64` preserves the separate Cortex-A57 user-mode QEMU execution; both
USIR and generated AArch64 paths pass. That binary was compiled on integrated
GPU source `675a57c66387e209f2a2d90806f9c6674ee8e06e`, which also contains
the CLC source change. `source-equivalence.json` verifies all 35 compilation
units and transitive project headers used by this test against exact CPU
commit `2fce4f307`. Unrelated VirtIO headers differ between the worktrees and
are not part of this test's compiler input. The adjacent GPU runner compile
failed on a host feature-macro redefinition in that initial parallel build;
its raw diagnostics are retained. The carry binary itself built and ran with
exit zero. No physical input or GPU action was performed by this regression.

`dns-xorps-stop` is the actual retry on `ee954faa75418543056268a9debdb43590264eb3`,
the CLC change applied to the prior network source. The unchanged image and
kernel now pass DHCP and real DNS, then enter APK's HTTPS path. At that point
the next unsupported instruction is `0F 57 C0` (`XORPS xmm0,xmm0`) at
`00007fc82c50b16f`, after 364,935,349 retired instructions. This is progress
past the observed checksum failure, not a claim that HTTPS has completed.

## XORPS witness

The 14 captured instruction bytes have one match in the unchanged official
Alpine `libcrypto.so.3`, file/ELF virtual offset `0x31216f`, SHA256
`562391bace1db9f892b4c99fbba2d682b0035eb0374fe7e90e073c7189297c19`.
The segment mapping gives inferred load base `0x7fc82c1f9000`. No function
symbol is asserted from the stripped library's nearest exported symbol.
The packet retains the entire runner register/XMM state, serial bytes,
disassembly, ELF headers, build identity and original launchers. The ELF is
not patched or replaced. Subsequent XORPS qualification belongs in its own
source/test receipt and an actual replay of these same guest artifacts.

Original evidence was copied byte-for-byte from Exoboot commits `d2b72487`
(DHCP/CLC boundary) and `8ee28c71` (CLC fixed, DNS/XORPS boundary). The raw
launchers contain the exact artifact hashes, time limits and process results.
