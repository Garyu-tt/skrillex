#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Real ELF fixtures for the synthetic link's full-symbol extent contract.
set -euo pipefail
export LC_ALL=C
case "$(uname -m)" in
    x86_64) arch=x86_64; instruction=ret ;;
    aarch64) arch=aarch64; instruction=ret ;;
    *) printf 'Unsupported host architecture\n' >&2; exit 2 ;;
esac
checker=${1:-$(dirname -- "$0")/check_p0_witness_link.sh}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
for size in exact zero oversized orphan; do
    case "$size" in
        exact) extent='.-skr_exoboot_p0_witness_v2' ;;
        zero) extent=0 ;;
        oversized|orphan) extent='.-skr_exoboot_p0_witness_v2+1' ;;
    esac
    cat > "$temp/input.s" <<ASM
.text
.globl skr_exoboot_p0_witness_v2
.type skr_exoboot_p0_witness_v2, %function
skr_exoboot_p0_witness_v2:
    $instruction
.size skr_exoboot_p0_witness_v2, $extent
ASM
    if [[ $size == orphan ]]; then
        printf '.section .init,"ax"\n%s\n' "$instruction" >> "$temp/input.s"
    fi
    printf '.section .rodata,"a"\n.byte 1\n.section .note.GNU-stack,""\n' >> "$temp/input.s"
    as -o "$temp/input.o" "$temp/input.s"
    if bash "$checker" "$arch" "$temp/input.o" > "$temp/result" 2>&1; then
        if [[ $size != exact ]]; then
            printf 'Unexpected acceptance: %s\n' "$size" >&2; exit 1
        fi
        grep -Fxq 'P0 synthetic relocation closure (no launch): PASS' "$temp/result"
    else
        if [[ $size == exact ]]; then cat "$temp/result" >&2; exit 1; fi
        if grep -Eq '^(P0_LINK_SMOKE_ARCH=|WITNESS_INPUT_SHA256=|P0 synthetic relocation closure)' "$temp/result"; then
            printf 'Unexpected qualification output: %s\n' "$size" >&2; exit 1
        fi
    fi
    printf '%s: PASS\n' "$size"
done
