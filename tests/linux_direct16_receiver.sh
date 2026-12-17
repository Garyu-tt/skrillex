#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The real runtime script resolves the two assembly BSS symbols. The only
# missing definition must be the independent board owner. Never provide one
# from a test or publish the result of this negative link.
set -eu
out=$1 cc=$2
obj=$out/linux-direct16-a57-receiver.o
tmp=$(mktemp -d "$out/.negative.XXXXXX")
trap 'rm -f -- "$tmp/link.elf" "$tmp/link.log"; rmdir -- "$tmp"' EXIT
if LC_ALL=C "$cc" -static -no-pie -nostdlib -Wl,--build-id=none,--gc-sections \
    -Wl,-T,tools/exoboot/linux_direct_runtime.ld "$obj" -lgcc \
    -o "$tmp/link.elf" >"$tmp/link.log" 2>&1; then
    echo "ABI2 receiver linked without a platform owner" >&2
    exit 1
fi
cat "$tmp/link.log"
test "$(grep -c 'undefined reference' "$tmp/link.log")" -eq 1
grep -q 'undefined reference.*skr_linux_direct16_platform_owns' "$tmp/link.log"
echo "LD16 receiver rejected final linkage without live board ownership: PASS"
