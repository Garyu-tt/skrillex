#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Close relocations using a synthetic layout, without creating a boot entry.
set -euo pipefail
export LC_ALL=C

# Hash via stdin so filenames cannot change GNU digest formatting.
# A successful command with no canonical output is not a usable receipt.
read_input_sha256() {
    local receipt size
    local pattern='^([0-9a-f]{64})  -$'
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
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
# Preserve trailing newlines in canonical filenames, and propagate realpath failure.
realpath -ze -- "$2" > "$temp/resolved-path"
IFS= read -r -d '' input_source < "$temp/resolved-path"
# Validate, link and hash the same private copy even if the caller replaces its file.
test -f "$input_source"
input="$temp/skrillex-preos-p0-witness.o"
cp -- "$input_source" "$input"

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
    realpath -ze -- "$3" > "$temp/resolved-path"
    IFS= read -r -d '' native < "$temp/resolved-path"
    test "$native" != "$input_source"
    test -f "$native"
    test ! "$native" -ef "$input_source"
    native_source=$native
    native="$temp/p0-native-return.o"
    cp -- "$native_source" "$native"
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
nm --defined-only "$elf" > "$temp/linked-symbols.txt"
grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_p0_witness_v2$' "$temp/linked-symbols.txt"
if [[ $# -eq 3 ]]; then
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
# A T symbol in a non-ALLOC section can survive nm without being loaded.
# Require each witness entry to be an ELF function in .text with a file-backed
# address in the single read/execute LOAD segment of the synthetic image.
objdump -t "$elf" > "$temp/linked-objdump.txt"
awk '$1 == "LOAD" && NF == 9 && $7 == "R" && $8 == "E" { print $3, $5; n++ }
     END { exit (n != 1) }' "$temp/segments.txt" > "$temp/executable-range.txt"
read -r exec_base exec_size < "$temp/executable-range.txt"
[[ $exec_base =~ ^0x[0-9a-f]{1,16}$ && $exec_size =~ ^0x[0-9a-f]{1,16}$ ]]
# A load segment can extend beyond .text. Require both full ranges.
objdump -h -j .text "$elf" > "$temp/text-section.txt"
awk '$1 ~ /^[0-9]+$/ && $2 == ".text" { print $4, $3; n++ }
     END { exit (n != 1) }' "$temp/text-section.txt" > "$temp/text-range.txt"
read -r text_base text_size < "$temp/text-range.txt"
[[ $text_base =~ ^[0-9a-f]{1,16}$ && $text_size =~ ^[0-9a-f]{1,16}$ ]]
full_extent_fits() {
    local address="$1" length="$2" range_base="$3" range_size="$4"
    [[ $address =~ ^[0-9a-f]{1,16}$ && $length =~ ^[0-9a-f]{1,16}$ ]] || return 1
    # Bound the whole nonempty extent using subtraction, not a wrapping end.
    (( range_base >= 0 && range_size > 0 && 16#$length > 0 &&
       16#$address >= range_base && 16#$address - range_base < range_size &&
       16#$length <= range_size - (16#$address - range_base) ))
}
require_loaded_text_symbol() {
    local row address length
    row=$(awk -v name="$1" '$NF == name { n++; if ($(NF-2) != ".text" || $(NF-3) != "F") bad=1; print $1, $(NF-1) }
         END { exit (bad || n != 1) }' "$temp/linked-objdump.txt") || return $?
    read -r address length <<< "$row" || return $?
    full_extent_fits "$address" "$length" "$exec_base" "$exec_size" &&
        full_extent_fits "$address" "$length" "0x$text_base" "0x$text_size"
}
require_loaded_text_symbol skr_exoboot_p0_witness_v2
if [[ $# -eq 3 ]]; then
    require_loaded_text_symbol exo_p0_native_return
fi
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
