#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
src=$(realpath "$1")
obj=$(realpath "$2")
lib=$(realpath "$3")
out=$4
mkdir "$out"
out=$(realpath "$out")
export TMPDIR="$out"
ulimit -c 0
for cc in gcc clang aarch64-linux-gnu-gcc
do
    set --
    if [ "$cc" = aarch64-linux-gnu-gcc ]; then set -- -static; fi
    nice -n18 "$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic \
         -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM \
         -I"$src/include" -I"$src/tests" -I"$src/source" \
         sequence.c "$obj/$cc/"*.o "$@" -o "$out/$cc"
    set --
    if [ "$cc" = aarch64-linux-gnu-gcc ]; then set -- qemu-aarch64 -cpu cortex-a57; fi
    echo "$cc"
    nice -n18 "$@" "$out/$cc" "$lib"
    # Text input must be refused before replay.
    refusal=0
    nice -n18 "$@" "$out/$cc" sequence.c 2>"$out/$cc.reject" || refusal=$?
    test "$refusal" = 2
    grep -qx "REFUSED original library identity or window" "$out/$cc.reject"
done
