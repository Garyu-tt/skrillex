#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Close relocations using a synthetic layout, without creating a boot entry.
set -euo pipefail
export LC_ALL=C

# Hash via stdin so filenames cannot change GNU digest formatting.
# A successful command with no canonical output is not a usable receipt.
read_input_sha256() {
    local receipt size
    local pattern='^([0-9a-f]{64})  -
        printf 'Invalid SHA-256 receipt for input: %s\n' "$1" >&2
        return 1
    fi
    printf '%s\n' "${BASH_REMATCH[1]}"
}

if [[ $# -lt 2 || $# -gt 3 ]]; then
    printf 'Usage: bash %s <aarch64|x86_64> <p0-witness.o> [aarch64-native-return.o]\n' "$0" >&2
    exit 2
fi

case "$1" in
    aarch64) machine='AArch64' ;;
    x86_64) machine='Advanced Micro Devices X86-64' ;;
    *) exit 2 ;;
esac
input=$(realpath -- "$2")
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT

readelf -hW "$input" > "$temp/input.txt"
grep -Eq '^  Class:[[:space:]]+ELF64$' "$temp/input.txt"
grep -Eq '^  Data:.*little endian$' "$temp/input.txt"
grep -Eq '^  Type:[[:space:]]+REL ' "$temp/input.txt"
grep -Eq "^  Machine:[[:space:]]+${machine}$" "$temp/input.txt"
nm -u "$input" > "$temp/input-undefined.txt"
test ! -s "$temp/input-undefined.txt"
nm --defined-only "$input" > "$temp/symbols.txt"
grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_p0_witness_v2$' "$temp/symbols.txt"

objects=("$input")
if [[ $# -eq 3 ]]; then
    # Optional second input: the unmodified Exoboot AArch64 control.
    # This neither supplies a reset vector nor executes a board call.
    test "$1" = aarch64
    native=$(realpath -- "$3")
    test "$native" != "$input"
    readelf -hW "$native" > "$temp/native-header.txt"
    grep -Eq '^  Class:[[:space:]]+ELF64$' "$temp/native-header.txt"
    grep -Eq '^  Data:.*little endian$' "$temp/native-header.txt"
    grep -Eq '^  Type:[[:space:]]+REL ' "$temp/native-header.txt"
    grep -Eq '^  Machine:[[:space:]]+AArch64$' "$temp/native-header.txt"
    nm -u "$native" > "$temp/native-undefined.txt"
    test ! -s "$temp/native-undefined.txt"
    nm --defined-only "$native" > "$temp/native-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+exo_p0_native_return$' "$temp/native-symbols.txt"
    objects+=("$native")
fi

cat > "$temp/layout.ld" <<'LINK'
PHDRS {
    code PT_LOAD FLAGS(5);
    read_only PT_LOAD FLAGS(4);
}
SECTIONS {
    . = 0x100000;
    .text : { *(.text .text.*) } :code
    . = ALIGN(0x10000);
    .rodata : { *(.rodata .rodata.*) } :read_only
    .eh_frame : { *(.eh_frame .eh_frame.*) } :read_only
    .data : { *(.data .data.*) } :read_only
    .bss : { *(.bss .bss.* COMMON) } :read_only
    ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "unexpected writable storage")
    /DISCARD/ : { *(.comment .note.GNU-stack) }
}
LINK
elf="$temp/layout-check-NOT-FIRMWARE.elf"
ld --no-undefined --entry=0 --build-id=none --fatal-warnings -z noexecstack \
    -T "$temp/layout.ld" -o "$elf" "${objects[@]}"
readelf -hW "$elf" > "$temp/header.txt"
readelf -lW "$elf" > "$temp/segments.txt"
readelf -rW "$elf" > "$temp/relocations.txt"
grep -Eq '^  Type:[[:space:]]+EXEC ' "$temp/header.txt"
grep -Eq '^  Entry point address:[[:space:]]+0x0$' "$temp/header.txt"
grep -Eq "^  Machine:[[:space:]]+${machine}$" "$temp/header.txt"
grep -Fxq 'There are no relocations in this file.' "$temp/relocations.txt"
nm -u "$elf" > "$temp/linked-undefined.txt"
test ! -s "$temp/linked-undefined.txt"
if [[ $# -eq 3 ]]; then
    nm --defined-only "$elf" > "$temp/linked-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_p0_witness_v2$' "$temp/linked-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+exo_p0_native_return$' "$temp/linked-symbols.txt"
fi
awk '
    $1 == "LOAD" {
        n++
        for (i = 7; i < NF; i++) {
            if ($i ~ /W/) bad = 1
            if ($i ~ /E/) executable++
        }
    }
    $1 == "INTERP" || $1 == "DYNAMIC" { bad = 1 }
    END { exit (bad || n != 2 || executable != 1) }
' "$temp/segments.txt"
witness_sha=$(read_input_sha256 "$input")
if [[ $# -eq 3 ]]; then
    native_sha=$(read_input_sha256 "$native")
fi
printf 'P0_LINK_SMOKE_ARCH=%s\nSYNTHETIC_VMA=0x100000\nENTRY=0\nHARDWARE=NOT_RUN\nFIRMWARE=NOT_BUILT\n' "$1"
printf 'WITNESS_INPUT_SHA256=%s\n' "$witness_sha"
if [[ $# -eq 3 ]]; then
    printf 'EXOBOOT_NATIVE_INPUT_SHA256=%s\n' "$native_sha"
fi
grep -E '^[[:space:]]+LOAD[[:space:]]' "$temp/segments.txt"
if [[ $# -eq 3 ]]; then
    printf 'EXOBOOT_NATIVE_AND_SKRILLEX_WITNESS_LINKED=1\n'
fi
printf 'P0 synthetic relocation closure (no launch): PASS\n'

    sha256sum < "$1" > "$temp/input-sha256.txt" || return $?
    # Command substitution strips trailing newlines and NUL bytes.
    size=$(wc -c < "$temp/input-sha256.txt") || return $?
    if [[ $size != 68 ]] || ! IFS= read -r receipt < "$temp/input-sha256.txt" || [[ ! $receipt =~ $pattern ]]; then
        printf 'Invalid SHA-256 receipt for input: %s\n' "$1" >&2
        return 1
    fi
    printf '%s\n' "${BASH_REMATCH[1]}"
}

if [[ $# -lt 2 || $# -gt 3 ]]; then
    printf 'Usage: bash %s <aarch64|x86_64> <p0-witness.o> [aarch64-native-return.o]\n' "$0" >&2
    exit 2
fi

case "$1" in
    aarch64) machine='AArch64' ;;
    x86_64) machine='Advanced Micro Devices X86-64' ;;
    *) exit 2 ;;
esac
input=$(realpath -- "$2")
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT

readelf -hW "$input" > "$temp/input.txt"
grep -Eq '^  Class:[[:space:]]+ELF64$' "$temp/input.txt"
grep -Eq '^  Data:.*little endian$' "$temp/input.txt"
grep -Eq '^  Type:[[:space:]]+REL ' "$temp/input.txt"
grep -Eq "^  Machine:[[:space:]]+${machine}$" "$temp/input.txt"
nm -u "$input" > "$temp/input-undefined.txt"
test ! -s "$temp/input-undefined.txt"
nm --defined-only "$input" > "$temp/symbols.txt"
grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_p0_witness_v2$' "$temp/symbols.txt"

objects=("$input")
if [[ $# -eq 3 ]]; then
    # Optional second input: the unmodified Exoboot AArch64 control.
    # This neither supplies a reset vector nor executes a board call.
    test "$1" = aarch64
    native=$(realpath -- "$3")
    test "$native" != "$input"
    readelf -hW "$native" > "$temp/native-header.txt"
    grep -Eq '^  Class:[[:space:]]+ELF64$' "$temp/native-header.txt"
    grep -Eq '^  Data:.*little endian$' "$temp/native-header.txt"
    grep -Eq '^  Type:[[:space:]]+REL ' "$temp/native-header.txt"
    grep -Eq '^  Machine:[[:space:]]+AArch64$' "$temp/native-header.txt"
    nm -u "$native" > "$temp/native-undefined.txt"
    test ! -s "$temp/native-undefined.txt"
    nm --defined-only "$native" > "$temp/native-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+exo_p0_native_return$' "$temp/native-symbols.txt"
    objects+=("$native")
fi

cat > "$temp/layout.ld" <<'LINK'
PHDRS {
    code PT_LOAD FLAGS(5);
    read_only PT_LOAD FLAGS(4);
}
SECTIONS {
    . = 0x100000;
    .text : { *(.text .text.*) } :code
    . = ALIGN(0x10000);
    .rodata : { *(.rodata .rodata.*) } :read_only
    .eh_frame : { *(.eh_frame .eh_frame.*) } :read_only
    .data : { *(.data .data.*) } :read_only
    .bss : { *(.bss .bss.* COMMON) } :read_only
    ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "unexpected writable storage")
    /DISCARD/ : { *(.comment .note.GNU-stack) }
}
LINK
elf="$temp/layout-check-NOT-FIRMWARE.elf"
ld --no-undefined --entry=0 --build-id=none --fatal-warnings -z noexecstack \
    -T "$temp/layout.ld" -o "$elf" "${objects[@]}"
readelf -hW "$elf" > "$temp/header.txt"
readelf -lW "$elf" > "$temp/segments.txt"
readelf -rW "$elf" > "$temp/relocations.txt"
grep -Eq '^  Type:[[:space:]]+EXEC ' "$temp/header.txt"
grep -Eq '^  Entry point address:[[:space:]]+0x0$' "$temp/header.txt"
grep -Eq "^  Machine:[[:space:]]+${machine}$" "$temp/header.txt"
grep -Fxq 'There are no relocations in this file.' "$temp/relocations.txt"
nm -u "$elf" > "$temp/linked-undefined.txt"
test ! -s "$temp/linked-undefined.txt"
if [[ $# -eq 3 ]]; then
    nm --defined-only "$elf" > "$temp/linked-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_p0_witness_v2$' "$temp/linked-symbols.txt"
    grep -Eq '[[:space:]]T[[:space:]]+exo_p0_native_return$' "$temp/linked-symbols.txt"
fi
awk '
    $1 == "LOAD" {
        n++
        for (i = 7; i < NF; i++) {
            if ($i ~ /W/) bad = 1
            if ($i ~ /E/) executable++
        }
    }
    $1 == "INTERP" || $1 == "DYNAMIC" { bad = 1 }
    END { exit (bad || n != 2 || executable != 1) }
' "$temp/segments.txt"
witness_sha=$(read_input_sha256 "$input")
if [[ $# -eq 3 ]]; then
    native_sha=$(read_input_sha256 "$native")
fi
printf 'P0_LINK_SMOKE_ARCH=%s\nSYNTHETIC_VMA=0x100000\nENTRY=0\nHARDWARE=NOT_RUN\nFIRMWARE=NOT_BUILT\n' "$1"
printf 'WITNESS_INPUT_SHA256=%s\n' "$witness_sha"
if [[ $# -eq 3 ]]; then
    printf 'EXOBOOT_NATIVE_INPUT_SHA256=%s\n' "$native_sha"
fi
grep -E '^[[:space:]]+LOAD[[:space:]]' "$temp/segments.txt"
if [[ $# -eq 3 ]]; then
    printf 'EXOBOOT_NATIVE_AND_SKRILLEX_WITNESS_LINKED=1\n'
fi
printf 'P0 synthetic relocation closure (no launch): PASS\n'
