#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the repository root. For a shallow checkout, first run:
# git fetch origin refs/pull/34/head
set -eu
revision=1037aa455fd2237ac75788d12e9a8fcc80d64c40
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/skrillex"
git show "$revision:include/skrillex/efi_pages.h" > "$tmp/skrillex/efi_pages.h"
git show "$revision:source/efi_pages.c" > "$tmp/efi_pages.c"
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -I"$tmp" -Iinclude \
    tests/efi_large_arena.c "$tmp/efi_pages.c" source/machine.c source/x64_mmu.c -o "$tmp/check"
"$tmp/check"
