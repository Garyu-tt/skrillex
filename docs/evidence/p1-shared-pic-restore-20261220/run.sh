#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "${1:-$here/../../..}" && pwd)
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe" "$tmp/block_fixture.inc" "$tmp/regular" "$tmp/sanitized"; rmdir -- "$tmp"' EXIT
cd "$root"
sha256sum --quiet -c "$here/source.sha256"
(cd "$here" && sha256sum source.sha256 shared_pic.c run.sh)
cc --version | head -n 1
# Import the prior helpers without running either single-device test suite.
sed 's/^int main(void) {/int prior_suite(void) {/' \
    docs/evidence/p1-drained-mmio-block-20261220/resume_block.c > "$tmp/block_fixture.inc"
for mode in regular sanitized; do
    case "$mode" in
      regular) set -- -O2 ;;
      sanitized) set -- -O1 -fsanitize=address,undefined -fno-sanitize-recover=all ;;
    esac
    cc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude -Isource -Itools/linux \
       -Idocs/evidence/p1-virtio-rebind-20261220 -I"$tmp" "$@" "$here/shared_pic.c" \
       -ffunction-sections -Wl,--gc-sections source/machine.c source/virtio_split.c \
       source/virtio_block.c source/x64_pic8259.c source/x64_uart16550.c source/x64_rtc.c \
       -o "$tmp/probe"
    "$tmp/probe" > "$tmp/$mode" || { cat "$tmp/$mode"; exit 1; }
    printf 'mode=%s ' "$mode"
    sha256sum < "$tmp/$mode"
done
cmp "$tmp/regular" "$tmp/sanitized"
cat "$tmp/regular"
