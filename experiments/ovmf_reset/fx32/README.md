# Legacy FX image SIMD fields

This isolated format test uses private guest RAM and integer byte copies.
The 512-byte legacy image places MXCSR at 24, its model mask at 28, and
eight 16-byte XMM registers at 160..287. The helper owns only those
fields. The test checks every other byte, including software bytes
464..511. The caller supplies the model mask independently of image
contents. No opcode or CPUID capability is installed by this component.
Full instruction support still needs x87 environment, abridged tags and
stack slots, and instruction preconditions and exception handling.

From this directory on Linux:

    cc -std=c11 -Wall -Wextra -Werror -pedantic check.c -o /tmp/fx32-check
    /tmp/fx32-check
    as --32 reference.S -o /tmp/fx32.o
    ld -m elf_i386 -Ttext 0 -e 0 --oformat binary /tmp/fx32.o -o /tmp/fx32.fd
    timeout 5 qemu-system-x86_64 -machine q35,accel=tcg -nodefaults -nic none -display none -serial none -monitor none -no-reboot -bios /tmp/fx32.fd -debugcon file:/tmp/fx32.out -d int -D /tmp/fx32.int
    test "$(cat /tmp/fx32.out)" = P
    nm /tmp/fx32.o | grep bad_alignment
    grep 'v=0d e=0000' /tmp/fx32.int

The reference emits P after restoring and saving MXCSR and 128 distinct XMM
bytes. The first fault must be #GP(0) at physical F0000 plus the
bad_alignment symbol. It runs on a separate synthetic ROM. The official
OVMF reference and firmware capability profile are unchanged.
