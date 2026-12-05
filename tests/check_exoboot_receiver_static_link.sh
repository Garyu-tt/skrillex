#!/bin/sh
# Linux x86-64: sh tests/check_exoboot_receiver_static_link.sh
# Linux AArch64 cross: CC=aarch64-linux-gnu-gcc RUNNER=qemu-aarch64 sh tests/check_exoboot_receiver_static_link.sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
cleanup() {
    rm -f -- "$tmp/caller.c" "$tmp/start.S" "$tmp/probe"
    rmdir -- "$tmp"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

cat > "$tmp/caller.c" <<'C'
#include "skrillex/exoboot_handoff.h"

int probe(void)
{
    static const char expected[] = "skrillex/machines/demo.ini";
    static const uint8_t slot[SKR_EXOBOOT_SLOT_SIZE] = {
        'S', 'K', 'R', 'H', 'A', 'N', 'D', '1', 1, 0, 0, 0,
        sizeof expected - 1, 0, 0, 0,
        's', 'k', 'r', 'i', 'l', 'l', 'e', 'x', '/',
        'm', 'a', 'c', 'h', 'i', 'n', 'e', 's', '/',
        'd', 'e', 'm', 'o', '.', 'i', 'n', 'i'
    };
    char path[SKR_EXOBOOT_PATH_CAP];
    if (skr_exoboot_machine_path(slot, sizeof slot, path) != 1)
        return 1;
    for (size_t i = 0; i < sizeof expected; ++i)
        if (path[i] != expected[i])
            return 2;
    return 0;
}
C

# Only the test harness uses a Linux syscall to report the result.
cat > "$tmp/start.S" <<'ASM'
.text
.globl _start
_start:
#if defined(__x86_64__) && !defined(__ILP32__)
    andq $-16, %rsp
    call probe
    movl %eax, %edi
    movl $60, %eax
    syscall
#elif defined(__aarch64__) && !defined(__ILP32__)
    bl probe
    mov x8, #93
    svc #0
#else
# error Unsupported Linux ABI
#endif
.section .note.GNU-stack,""
ASM

"${CC:-cc}" -std=c11 -O2 -ffreestanding -fno-stack-protector \
    -static -nostdlib -no-pie -Wl,-e,_start \
    -I "$root/include" "$tmp/start.S" "$tmp/caller.c" \
    "$root/source/exoboot_handoff.c" -o "$tmp/probe"

if [ -n "${RUNNER:-}" ]; then
    "$RUNNER" "$tmp/probe"
else
    "$tmp/probe"
fi
printf '%s\n' 'Exoboot V1 static link and valid-slot call: PASS'
