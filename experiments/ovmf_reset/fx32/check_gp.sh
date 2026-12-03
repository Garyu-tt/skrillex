#!/bin/sh
# Run from this directory. Requires QEMU TCG, binutils, cc and timeout.
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
as --32 --defsym GP_FRAME=1 reference.S -o "$work/reference.o"
ld -m elf_i386 -Ttext 0 -e 0 --oformat binary "$work/reference.o" -o "$work/code.fd"
symbol() { nm "$work/reference.o" | awk -v n="$1" '$3==n { print $1 }'; }
fault=$(symbol bad_alignment)
timeout 5 qemu-system-x86_64 \
    -machine q35,accel=tcg -nodefaults -nic none -display none -monitor none -serial none \
    -no-reboot -bios "$work/code.fd" -d int -D "$work/trace"
ip=$(printf '%08x' "$((0xf0000 + 0x$fault))")
grep -Eq "0: v=0d e=0000 .*IP=0008:0*$ip " "$work/trace"
grep -q "EAX=00000000 EBX=$ip ECX=00000008 EDX=00010046" "$work/trace"
grep -q 'ESI=00003f80 EDI=00000000 EBP=00000000 ESP=00007ff0' "$work/trace"
cc -std=c11 -Wall -Wextra -Werror -pedantic -I../../../include gp_check.c ../../../source/machine.c -o "$work/check"
"$work/check" "$work/code.fd" "$fault" "$(symbol gp_handler)" "$(symbol idt)" "$(symbol gdt)"
