# Legacy FX image SIMD fields

This isolated format test uses private guest RAM and integer byte copies.
The 512-byte legacy image places MXCSR at 24, its model mask at 28, and
eight 16-byte XMM registers at 160..287. The lanes helper owns only those
fields. The test checks every other byte, including software bytes
464..511. The caller supplies the model mask independently of image
contents. No opcode or CPUID capability is installed by this component.
The combined x87.h format also transfers FCW, FSW (including TOP),
abridged FTW, the 11-bit FOP, 32-bit FIP/FDP and legacy selectors.
FTW bit n denotes physical Rn. The ten-byte payload in logical slot i
comes from physical register (TOP+i) modulo eight, including empty slots.
This is a format component; instruction preconditions and exceptions
remain separate.

From this directory on Linux:

    cc -std=c11 -Wall -Wextra -Werror -pedantic check.c -o /tmp/fx32-check
    /tmp/fx32-check
    as --32 reference.S -o /tmp/fx32.o
    ld -m elf_i386 -Ttext 0 -e 0 --oformat binary /tmp/fx32.o -o /tmp/fx32.fd
    timeout 5 qemu-system-x86_64 -machine q35,accel=tcg -nodefaults -nic none -display none -serial none -monitor none -no-reboot -bios /tmp/fx32.fd -debugcon file:/tmp/fx32.out -d int -D /tmp/fx32.int
    cc -std=c11 -Wall -Wextra -Werror -pedantic x87_check.c -o /tmp/fx32-x87-check
    /tmp/fx32-x87-check /tmp/fx32.out
    nm /tmp/fx32.o | grep bad_alignment
    grep 'v=0d e=0000' /tmp/fx32.int

The reference pushes +1 and -3, saves the nonempty stack, resets x87,
restores it, and saves again. Debug output contains P and the 512-byte
second image. The checker verifies TOP=6, physical FTW=C0, both ext80
payloads, MXCSR, all XMM bytes, and software-owned bytes 464..511.
It re-encodes the captured image and compares all bytes. The first fault must be #GP(0) at physical F0000 plus the
bad_alignment symbol. It runs on a separate synthetic ROM. The official
OVMF reference and firmware capability profile are unchanged.

The isolated step.h executor accepts only unprefixed 0F AE 05/0D disp32
with flat 32-bit CS/DS, CPL0 and paging off. The harness supplies test-only
FXSR, SSE and OSFXSR inputs. The official reset CPU does not inherit them.
A host stop records the fault condition before retiring the instruction.
No guest exception handler is invoked. The full operand must fit in one RAM
mapping, with execute permission for code and directional access for data.
Run after the QEMU fixture above, from this directory:

    cc -std=c11 -Wall -Wextra -Werror -pedantic -I../../../include step_check.c ../../../source/machine.c -o /tmp/fx-step
    /tmp/fx-step /tmp/fx32.out

Reference: Intel SDM volume 2, FXSAVE and FXRSTOR, legacy memory operand
encoding and Protected Mode Exceptions.
