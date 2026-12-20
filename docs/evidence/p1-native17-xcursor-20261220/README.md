# G08 byte rotate in the stock X11 cursor path

The physical Switch Lite [G08 terminal record](https://github.com/Garyu-tt/exoboot/blob/6c38369b94d127f793f5a67800c6ac637b0d82e5/docs/evidence/p1-g08-native16-physical-20261220/G08-CLOSED-1849.md)
followed Xorg READY and a successful xdpyinfo. The guest stopped after
7,996,418,114 retired instructions at RIP `000070a593fe91d4`. No client
window was confirmed. This is a CPU translation fix. It makes no host
display, guest library or GPU changes.

## Attribution and minimal reproduction

The 15-byte fingerprint in the terminal record is
`af19206f6c0247da3872f1d98d9516a3ffd44628a28b50ff80ebf252c954ec7c`.
[Offline evidence](origin.json) identifies one matching 4 KiB offset
among 786,432 ext4 blocks. The sequence occurs once in the reconstructed
regular ELF files and nowhere in the diagnostic initramfs ELF files.
The executable match is libXcursor.so.1.0.2, build ID
`cb35a1e70bf5fa97ec0823632a0b515829f9dddb`, file and virtual offset
0x71d4, XcursorImageHash +0x64. The load bias 0x70a593fe2000 is inferred
without a process map. The calling process remains unverified.

[Reproducer](reproduce.c) runs D2 C0 alone, with CL=1. The reference
runner in 612cc924d2c54d9b46a53ff565e9d500311479ae gave the first row.
The patched source gave the second. Status 6 exhausts the one-instruction budget.

```text
status=5 retired=0 delta=0 rax=0123456789abcd81 CF=1 OF=0 mmio=0
status=6 retired=1 delta=2 rax=0123456789abcd03 CF=1 OF=1 mmio=0
```

## Verification

* Flat system-mode register ROL/ROR now use register slices for byte destinations.
  D0, C0 and D2 select AH through BH only without REX and preserve every unselected bit.
  The original CL is read before a CL or CH update. The five-bit masked count
  controls flag effects. Only the data rotation uses its low three bits.
  Counts 8, 16 and 24 refresh CF. OF is defined for masked count one,
  unchanged for zero and marked undefined for larger counts.
* The [x86-64 oracle](oracle/README.md) checked 109,314,048 cases per compiler
  with native GCC and Clang builds on x86-64. The oracle excludes undefined OF.
  The [system regression](../../../tests/x64_rotate_byte_regression.c)
  passed 9,312 register, direction, flag and count cases on USIR and on the
  AArch64 emitter under QEMU Cortex-A57. Clang ASan and UBSan passed on USIR.
  The paged tests now check the results of three previously rejected forms.
  Restrictions on memory, carry rotations, prefixes and the application
  profile retain explicit negative coverage. Existing 32/64-bit CL rotate,
  integer ALU, shift and paged regressions passed.
* The [44-byte loop](sequence/README.md) reads the original library externally.
  The 16 synthetic rows exercised 288 rotates and 64 skips in 4,720 guest
  instructions each in single-step and continuous runs. GCC and Clang
  passed on USIR. A cross-build passed both USIR and native emission under
  QEMU Cortex-A57. This ends at 0x71ec, before the remainder of the function.
* Physical Native17 tests and a fresh X11 client run are separate milestones.

## Reproduction from the repository root

Use read-only inputs STOCK_EXT4 and G02_CPIO. The sequence test also needs
the exact original ELF identified above. See the two linked test directories
for the hardware and loop procedures. No disk or library is redistributed.

```bash
set -euo pipefail
D=docs/evidence/p1-native17-xcursor-20261220
T=$(mktemp -d)
python3 -IB "$D/g08_origin.py" "$STOCK_EXT4" "$G02_CPIO" "$T/result.json" >/dev/null
cmp "$T/result.json" "$D/origin.json"
make BUILD_DIR="$T" "$T"/{,aarch64/}{x64_rotate_byte_regression,x64-paged,exodus-alu-matrix,exodus-shift-matrix}
for name in x64_rotate_byte_regression x64-paged exodus-alu-matrix exodus-shift-matrix
do
  "$T/$name"
  qemu-aarch64 -cpu cortex-a57 "$T/aarch64/$name"
done
cc -std=c11 -O2 -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -Iinclude -Itests "$D/reproduce.c" \
   source/{usir,usir_opt,aarch64_emit,native_code,block_cache,x64_lift,x64_run,x64_aot}.c \
   source/{pe64_image,elf64_image,x64_interrupt,x64_lapic,x64_mmu,machine,x64_syscall,x64_cpuid}.c \
   -o "$T/reproduce"
"$T/reproduce"
```
