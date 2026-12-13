#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cc=${1:-${CC:-cc}}
nm_tool=${2:-${NM:-nm}}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

common="-I$repo/include -I$repo/source -std=c11 -Wall -Wextra -Werror -Wpedantic -ffreestanding"
profile="-DSKR_X64_NATIVE_BORROWED=1
-DSKR_X64_REFERENCE_BORROWED=1
-DSKR_X64_CACHE_ENTRIES=0
-DSKR_USIR_NO_HEAP=1
-DSKR_BLOCK_CACHE_NO_HEAP=1
-DSKR_NATIVE_CODE_BARE_METAL=1
-DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u
-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u
-DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u"

# shellcheck disable=SC2086
"$cc" $common $profile -c "$repo/source/x64_run.c" -o "$tmp/valid.o"

undefined=$($nm_tool -u "$tmp/valid.o")
if printf '%s\n' "$undefined" | awk '{print $NF}' | grep -Eq \
   '^(malloc|calloc|realloc|free|skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$'; then
    echo "borrowed native runner retained an owning/optimizer symbol" >&2
    printf '%s\n' "$undefined" >&2
    exit 1
fi
printf '%s\n' "$undefined" | awk '{print $NF}' |
    grep -Fx 'skr_native_code_execute_machine' >/dev/null

expect_failure() {
    label=$1
    expected=$2
    shift 2
    if "$cc" $common "$@" -c "$repo/source/x64_run.c" \
       -o "$tmp/$label.o" >"$tmp/$label.out" 2>&1; then
        echo "$label unexpectedly compiled" >&2
        exit 1
    fi
    if ! grep -F "$expected" "$tmp/$label.out" >/dev/null; then
        echo "$label failed without the required contract diagnostic" >&2
        cat "$tmp/$label.out" >&2
        exit 1
    fi
}

base="-DSKR_X64_NATIVE_BORROWED=1
-DSKR_X64_REFERENCE_BORROWED=1
-DSKR_X64_CACHE_ENTRIES=0
-DSKR_USIR_NO_HEAP=1
-DSKR_BLOCK_CACHE_NO_HEAP=1
-DSKR_NATIVE_CODE_BARE_METAL=1
-DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u
-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u
-DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u"

# Each invocation is intentionally explicit: removing one required platform
# promise must fail closed before a runner object can be produced.
# shellcheck disable=SC2086
expect_failure no_borrowed \
    'SKR_X64_NATIVE_BORROWED requires SKR_X64_REFERENCE_BORROWED' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_CACHE_ENTRIES=0 \
    -DSKR_USIR_NO_HEAP=1 -DSKR_BLOCK_CACHE_NO_HEAP=1 \
    -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure cache_enabled \
    'SKR_X64_NATIVE_BORROWED requires SKR_X64_CACHE_ENTRIES=0' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=1 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_usir_no_heap \
    'SKR_X64_NATIVE_BORROWED requires SKR_USIR_NO_HEAP' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_BLOCK_CACHE_NO_HEAP=1 \
    -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_cache_no_heap \
    'SKR_X64_NATIVE_BORROWED requires SKR_BLOCK_CACHE_NO_HEAP' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_backend \
    'SKR_X64_NATIVE_BORROWED requires SKR_NATIVE_CODE_BARE_METAL' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_base \
    'SKR_NATIVE_CODE_BARE_METAL_BASE is required by SKR_X64_NATIVE_BORROWED' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_bytes \
    'SKR_NATIVE_CODE_BARE_METAL_BYTES is required by SKR_X64_NATIVE_BORROWED' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure no_alignment \
    'SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT is required by SKR_X64_NATIVE_BORROWED' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u

expect_failure bad_alignment \
    'SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT must be a power of two at least 4' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x10000u \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=6

expect_failure short_arena \
    'native emitter arena must hold one complete x64 block' \
    -DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
    -DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
    -DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
    -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
    -DSKR_NATIVE_CODE_BARE_METAL_BYTES=0xfffcu \
    -DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u

expect_failure reference_only \
    'SKR_X64_NATIVE_BORROWED is incompatible with SKR_X64_REFERENCE_ONLY' \
    $base -DSKR_X64_REFERENCE_ONLY=1
