#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "${1:-$here/../../..}" && pwd)
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe" "$tmp/regular" "$tmp/sanitized"; rmdir -- "$tmp"' EXIT
cd "$root"
sha256sum --quiet -c "$here/source.sha256"
(cd "$here" && sha256sum source.sha256 resume_block.c run.sh)
cc --version | head -n 1
for mode in regular sanitized; do
    case "$mode" in
      regular) set -- -O2 ;;
      sanitized) set -- -O1 -fsanitize=address,undefined -fno-sanitize-recover=all ;;
    esac
    cc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude -Isource -Itools/linux \
       -Idocs/evidence/p1-virtio-rebind-20261220 "$@" "$here/resume_block.c" \
       source/machine.c source/virtio_split.c source/virtio_block.c source/x64_pic8259.c \
       -o "$tmp/probe"
    "$tmp/probe" > "$tmp/$mode"
    printf 'mode=%s ' "$mode"
    sha256sum < "$tmp/$mode"
done
cmp "$tmp/regular" "$tmp/sanitized"
cat "$tmp/regular"
