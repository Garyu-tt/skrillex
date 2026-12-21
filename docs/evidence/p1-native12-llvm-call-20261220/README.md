# Native12 regression for the Ubuntu LLVM TLS call

Physical G03 on Switch Lite, Native11 eb8e343d44fd297e2dee77eefabb5450288d1913,
stopped on 2026-12-20 at 00:35:12 UTC after the original Ubuntu X
server opened DRM card0 and loaded glamoregl. The closed runner log
has SHA-256 `7531a52643ed9bfae71f396087f4627bdf5063a4544fa7f61cb2fc3f709d499f`.

```text
stop=unsupported guest instruction rip=00007017dc2bf65b retired=6075648321 opcode=66 memory=00007ffccecbf820 port=0000 calls=755382
guest-code-fingerprint version=1 rip=00007017dc2bf65b window=15 length=15 complete=1 sha256=ad86eedd32bd54b20b2e5436c94322f19cc332bc00638705c9e2f7ab2895b362
```

[Offline attribution](attribution.json) found exactly one matching window
in /usr/lib/x86_64-linux-gnu/libLLVM.so.20.1. The scan covers 786,432
ext4 blocks at the RIP page offset, every byte offset of 2,748 original
ELF files and 20 initramfs ELF members. The match in executable segment 1
at ELF VA 0x48bf65b is inside llvm::initializeCodeGenerationPass + 0x3b.
An independent debugfs read of inode 6733 and an executable-segment scan
confirmed the result. The image was opened read-only.

```sh
python3 -B attribute_g03.py "$DISK" "$CPIO" new-report.json
cmp new-report.json attribution.json
```

The first eight bytes, 66 66 48 e8 ad 10 5a fc, encode a direct near
call with rel32 displacement -61,206,355 and a final REX.W. The PLT
entry resolves to __tls_get_addr through the JUMP_SLOT relocation.
The RIP and ELF imply a load bias of 0x7017d7a00000. No live process
map was captured. The presence of LLVM says nothing conclusive about
the renderer selected by the guest.

## One-instruction result

[reproduce.c](reproduce.c) runs just the observed instruction at its
actual user RIP in the existing system fixture. Link in place of
tests/x64_system_stack_regression.c using the same Makefile X64_TEST
sources and add -DSKR_DIAGNOSTIC_TRACK_OS_XMM=1. The before result was
observed at aad2350fbe7efb72f6b98cd20e2b85bc683b0d56 prior to editing
x64_lift.c. The new result follows it here.

```text
unsupported=1 retired=0 rip=00007017dc2bf65b stack_bytes=0 top=a5a5a5a5a5a5a5a5
unsupported=0 retired=1 rip=00007017d8860710 stack_bytes=8 top=00007017dc2bf663
```

The original parser stopped at a second operand-size override and
also excluded REX from the direct CALL path. The correction handles
the bounded operand-size padding plus final REX.W only when followed
by E8, reusing the existing signed displacement and transactional
near-call stack handling. Other opcodes retain their existing policy.
No TLS implementation, host callback or ELF substitution is involved.

## Controls

Run `sh oracle/run.sh` here on Linux x86-64. The [hardware oracle](oracle/result.txt)
ran twice with identical output on Intel i5-11300H under WSL2. Its
linker placement preserves the original displacement and the entire
eight-byte instruction. It checked the full-width pushed return address,
stack and flags. Other Intel-specific controls do not expand the
supported guest profile.

From the repository root run the following stack suite and its focused
test. Both passed on the WSL AMD64 reference path and under QEMU
Cortex-A57 for AArch64. Physical hardware qualification is separate.

```sh
make BUILD_DIR=build build/x64-system-stack build/aarch64/x64-system-stack
build/x64-system-stack --tls-call
build/x64-system-stack
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-stack --tls-call
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-stack
```

The focused checks cover the actual instruction, all REX.W variants,
lengths through 15 bytes, seven missing-page boundaries, both directions
at CPL 0 and 3, return-address width, unchanged flags and registers, a
split-stack fault and successful retry, and negative prefix controls.
