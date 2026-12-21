#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Internal second stage. The input is build.sh's private output.
set -euo pipefail
ulimit -c 0
ulimit -v 524288
umask 077
python3 -IB -c 'import os,sys; sys.exit(os.nice(0)!=19 or len(os.sched_getaffinity(0))!=1)'
here=$(cd "$(dirname "$0")" && pwd -P)
out=$(realpath "$1")
export TMPDIR="$out"
cd "$out"
echo 'cb818f0112a5a982cb22c0647452220c08973194029fd91c1af1bb4834c6b38e  flags.sh' | sha256sum --quiet -c -
source ./flags.sh
python3 -IB "$here/overlay.py"
for profile in original reverse; do
    opts=()
    if [[ $profile == reverse ]]; then
        cd "$out/variant"; opts=("${skew[@]}")
    else
        cd "$out/base"
    fi
    for mode in baseline ranges; do
        flags=()
        main=workload
        native=disabled
        if [[ $mode == ranges ]]; then
            flags=(-DSKR_DIAGNOSTIC_SYNC_RANGES=1)
            native=ranges
            main=lines
        fi
        stem="$out/$profile-$mode"
        "$cross" "${common[@]}" "${arch[@]}" "${opts[@]}" "${flags[@]}" -I"$out" \
            "$out/$main.c" "$out/common/"*.o "$out/$profile.o" "$out/$native-native.o" \
            -static -pthread -Wl,--gc-sections \
            -Wl,--wrap=skr_aarch64_emit_machine,--wrap=skr_native_code_execute_machine,--wrap=skr_machine_ram_span \
            -o "$stem"
        if ! qemu-aarch64 -cpu cortex-a57 "$stem" > "$stem.stdout" 2> "$stem.stderr"; then
            tail -3 "$stem.stderr" >&2
            exit 1
        fi
    done
    cmp "$out/$profile-baseline.stdout" "$out/$profile-ranges.stdout"
done
cd "$out"
python3 -IB "$here/report.py" > lines.json
python3 -IB "$here/mutations.py"
if [[ -f "$here/result.json" ]]; then cmp lines.json "$here/result.json"; fi
cat lines.json
