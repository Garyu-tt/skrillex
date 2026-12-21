#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "${1:-$here/../../..}" && pwd)
cd "$root"
base=7c7e1004b79c6abe2ae4a5abfe8756a52ce04153
shared=docs/evidence/p1-virtio-rebind-20261220
inputs="source/virtio_split.c source/virtio_block.c source/virtio_mmio.c source/machine.c source/linux_direct_sha256.h include/skrillex/machine.h include/skrillex/virtio_split.h include/skrillex/virtio_block.h include/skrillex/virtio_mmio.h $shared/rebind_block.c"
printf 'base=%s\n' "$base"
for f in $inputs; do
    [ "$(git rev-parse "$base:$f")" = "$(git hash-object --no-filters "$f")" ] || {
        printf 'Source differs from base: %s\n' "$f" >&2; exit 1
    }
done
cc --version | head -n 1
(cd "$here" && sha256sum mmio_idle.c)
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe"; rmdir -- "$tmp"' EXIT
for mode in regular sanitized; do
    case "$mode" in
      regular) set -- -O2 ;;
      sanitized) set -- -O1 -fsanitize=undefined,address -fno-sanitize-recover=all ;;
    esac
    # The fixture already includes virtio_mmio.c and the shared helpers.
    cc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude -Isource -I"$shared" \
        "$@" "$here/mmio_idle.c" source/virtio_block.c source/virtio_split.c source/machine.c \
        -o "$tmp/probe"
    printf 'mode=%s\n' "$mode"
    "$tmp/probe"
done
