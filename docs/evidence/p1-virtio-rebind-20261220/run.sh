#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "${1:-$here/../../..}" && pwd)
cd "$root"
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe"; rmdir -- "$tmp"' EXIT
printf 'compiler='
cc --version | head -n 1
sha256sum include/skrillex/virtio_split.h source/virtio_split.c source/virtio_block.c \
    source/virtio_mmio.c source/machine.c
(cd "$here" && sha256sum rebind_block.c)
for mode in regular sanitized; do
    case "$mode" in
      regular) set -- -O2 ;;
      sanitized) set -- -O1 -fsanitize=undefined,address -fno-sanitize-recover=all ;;
    esac
    cc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude "$@" "$here/rebind_block.c" \
        source/virtio_block.c source/virtio_split.c source/virtio_mmio.c source/machine.c \
        -o "$tmp/probe"
    printf 'mode=%s\n' "$mode"
    "$tmp/probe"
done
