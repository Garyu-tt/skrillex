#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Native x86-64 host regression for the synthetic link receipt.
set -euo pipefail
export LC_ALL=C
checker=${1:-$(dirname -- "$0")/check_p0_witness_link.sh}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
for kind in function object notype; do
    cat > "$temp/$kind.s" <<ASM
.text
.globl skr_exoboot_p0_witness_v2
.type skr_exoboot_p0_witness_v2,@$kind
skr_exoboot_p0_witness_v2:
.byte 0xc3
.size skr_exoboot_p0_witness_v2, .-skr_exoboot_p0_witness_v2
.section .rodata
.byte 0
ASM
    as --64 -o "$temp/$kind.o" "$temp/$kind.s"
    if bash "$checker" x86_64 "$temp/$kind.o" > "$temp/$kind.log" 2>&1; then
        if [[ $kind != function ]]; then
            printf 'Unexpected PASS for %s symbol\n' "$kind" >&2
            exit 1
        fi
        grep -Fxq 'P0 synthetic relocation closure (no launch): PASS' "$temp/$kind.log"
    else
        if [[ $kind == function ]]; then
            cat "$temp/$kind.log" >&2
            exit 1
        fi
        if grep -Fq 'P0 synthetic relocation closure (no launch): PASS' "$temp/$kind.log"; then
            exit 1
        fi
    fi
    printf '%s: expected result\n' "$kind"
done
