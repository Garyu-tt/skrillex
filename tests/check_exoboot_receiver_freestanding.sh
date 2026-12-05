#!/bin/sh
# Usage: CC=aarch64-linux-gnu-gcc NM=aarch64-linux-gnu-nm sh tests/check_exoboot_receiver_freestanding.sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
cleanup() {
    rm -f -- "$tmp/receiver.o" "$tmp/undefined" "$tmp/defined"
    rmdir -- "$tmp"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
LC_ALL=C
export LC_ALL

"${CC:-cc}" -std=c11 -O2 -ffreestanding -Wall -Wextra -Werror -pedantic \
    -I "$root/include" -c "$root/source/exoboot_handoff.c" -o "$tmp/receiver.o"
"${NM:-nm}" -u "$tmp/receiver.o" > "$tmp/undefined"
if [ -s "$tmp/undefined" ]; then
    printf '%s\n' 'Unexpected external dependency in V1 receiver:' >&2
    cat "$tmp/undefined" >&2
    exit 1
fi

"${NM:-nm}" -g --defined-only "$tmp/receiver.o" > "$tmp/defined"
grep -Eq '[[:space:]]T[[:space:]]+skr_exoboot_machine_path$' "$tmp/defined" || {
    printf '%s\n' 'Expected V1 receiver entry point is missing.' >&2
    exit 1
}
printf '%s\n' 'Exoboot V1 receiver freestanding symbols: PASS'
