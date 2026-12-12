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
    status=0
    bash "$checker" x86_64 "$temp/$kind.o" > "$temp/$kind.log" 2>&1 || status=$?
    expected=1
    if [[ $kind == function ]]; then expected=0; fi
    if [[ $status != "$expected" ]]; then
        cat "$temp/$kind.log" >&2
        printf 'Unexpected status for %s: %s (expected %s)\n' "$kind" "$status" "$expected" >&2
        exit 1
    fi
    if [[ $expected == 0 ]]; then
        # A PASS marker alone is not a complete or correctly bound receipt.
        digest=$(sha256sum < "$temp/$kind.o")
        digest=${digest%% *}
        expected_fields=$(printf '%s\n' \
            'P0_LINK_SMOKE_ARCH=x86_64' 'SYNTHETIC_VMA=0x100000' 'ENTRY=0' \
            'HARDWARE=NOT_RUN' 'FIRMWARE=NOT_BUILT' "WITNESS_INPUT_SHA256=$digest" \
            'P0 synthetic relocation closure (no launch): PASS')
        actual_fields=$(grep -E '^(P0_LINK_SMOKE_ARCH=|SYNTHETIC_VMA=|ENTRY=|HARDWARE=|FIRMWARE=|WITNESS_INPUT_SHA256=|EXOBOOT_NATIVE_INPUT_SHA256=|EXOBOOT_NATIVE_AND_SKRILLEX_WITNESS_LINKED=|P0 synthetic relocation closure .*: PASS)' "$temp/$kind.log")
        if [[ $actual_fields != "$expected_fields" ]]; then
            cat "$temp/$kind.log" >&2
            printf 'Incomplete or incorrect qualification receipt\n' >&2
            exit 1
        fi
    elif grep -Eq '^(P0_LINK_SMOKE_ARCH=|SYNTHETIC_VMA=|ENTRY=|HARDWARE=|FIRMWARE=|WITNESS_INPUT_SHA256=|EXOBOOT_NATIVE_INPUT_SHA256=|EXOBOOT_NATIVE_AND_SKRILLEX_WITNESS_LINKED=|P0 synthetic relocation closure .*: PASS)' "$temp/$kind.log"; then
        printf 'Unexpected qualification receipt for %s symbol\n' "$kind" >&2
        exit 1
    fi
    printf '%s: expected result\n' "$kind"
done
