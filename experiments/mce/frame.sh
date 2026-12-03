#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
mmu=$(realpath "${1:?pass an absolute path to the clean PR 14 checkout}")
test "$(git -C "$mmu" rev-parse HEAD)" = 7adb8ae40f0e3a1c6ee3c6af399c724e61091e27
git -C "$mmu" diff --quiet HEAD -- include source
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
as --64 --defsym ENABLE_MCE=1 -o "$work/probe.o" probe.S
ld -m elf_x86_64 -Ttext=0 --oformat=binary -e 0 -o "$work/probe.bin" "$work/probe.o"
cc -std=c11 -pedantic -Wall -Wextra -Werror -I"$mmu/include" frame.c \
    "$mmu"/source/{x64_interrupt,x64_lapic,x64_mmu,machine}.c -o "$work/test"
"$work/test" < "$work/probe.bin"
