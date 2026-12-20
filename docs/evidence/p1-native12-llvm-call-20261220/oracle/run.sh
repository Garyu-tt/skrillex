#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")"
export LC_ALL=C
ulimit -c 0
tmp=$(mktemp -d ./call-oracle.XXXXXXXX)
trap 'rm -f -- "$tmp/oracle"; rmdir -- "$tmp"' EXIT
uname -srm
sed -n '/^model name[[:space:]]*:/ {p;q;}' /proc/cpuinfo
cc=${CC:-gcc}
"$cc" --version | head -1
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -D_POSIX_C_SOURCE=200809L \
    -fno-pie -no-pie -Wl,-z,noexecstack -Wl,--section-start=.probe_sites=0x48bf65b \
    -Wl,--section-start=.probe_target=0xe60710 call_oracle.c -o "$tmp/oracle"
sha256sum call_oracle.c run.sh
"$tmp/oracle"
