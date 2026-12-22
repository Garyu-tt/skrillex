#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
ulimit -c 0
umask 077
if [[ $# != 1 ]]; then echo "usage: nice -n 18 bash verify.sh LOCAL_SKRILLEX" >&2; exit 2; fi
if ! python3 -B -c 'import os,sys; sys.exit(os.nice(0)<18)'; then echo 'use nice -n 18' >&2; exit 2; fi
root=$(cd "$(dirname "$0")" && pwd -P)
repo=$(realpath "$1")
commit=8725ef5df3d32e8d699586880e7f425cba21dd72
tree=4296242fe3615e7777b647e2127fdd730509a739
read_git() { git -c safe.directory="$repo" --no-optional-locks -C "$repo" "$@"; }
[[ $(read_git rev-parse "$commit^{tree}") == "$tree" ]]
out=$(mktemp -d "$root/replay.XXXXXXXX")
echo "Private build: $out" >&2
export TMPDIR="$out"
mkdir "$out/base" "$out/variant" "$out/common"
read_git archive --format=tar "$commit" include source 'tests/x64_native_fixed_cache*' \
    'tests/x64_paged*' >"$out/source.tar"
for dir in base variant; do tar xf "$out/source.tar" -C "$out/$dir"; done
patch --batch --fuzz=0 -s -d "$out/variant" -p1 <"$root/reverse.patch"
source "$root/flags.sh"
cd "$out/base"
sed '/^int main(void)/,$d' tests/x64_native_fixed_cache_diagnostics.c >"$out/diagnostics.inc"
for file in "${units[@]}"; do
    "$cross" "${common[@]}" "${arch[@]}" -c "source/$file.c" -o "$out/common/$file.o"
done
compile_runner() {
    "$cross" "${common[@]}" "${arch[@]}" "${@:2}" -c source/x64_run.c -o "$out/$1.o"
}
compile_runner original
compile_runner four-old -USKR_X64_FIXED_CACHE_2WAY -DSKR_X64_FIXED_CACHE_4WAY=1
cd "$out/variant"
compile_runner disabled
compile_runner four-off -USKR_X64_FIXED_CACHE_2WAY -DSKR_X64_FIXED_CACHE_4WAY=1
cmp "$out/original.o" "$out/disabled.o"
cmp "$out/four-old.o" "$out/four-off.o"
compile_runner reverse "${skew[@]}"
# Explicitly reject inconsistent build requests.
for bad in -USKR_X64_FIXED_CACHE_2WAY -DSKR_X64_FIXED_CACHE_4WAY=1 \
           -USKR_X64_FIXED_CACHE_DENSE -DSKR_X64_FIXED_CACHE_2WAY=0 \
           -DSKR_X64_FIXED_CACHE_SKEW_REVERSE=2; do
    if "$cross" "${common[@]}" "${arch[@]}" "${skew[@]}" "$bad" -E \
        source/x64_run.c >/dev/null 2>"$out/expected.txt"; then exit 1; fi
    grep -q 'error: #error reverse skew requires' "$out/expected.txt"
done
for kind in original reverse; do
    opts=()
    if [[ $kind = reverse ]]; then
        cd "$out/variant"; opts=("${skew[@]}")
    else
        cd "$out/base"
    fi
    cc "${common[@]}" "${opts[@]}" -fsanitize=undefined -fno-sanitize-recover=all \
        "$root/policy.c" -o "$out/policy-$kind"
    "$out/policy-$kind" >"$out/layout-$kind.json"
    arm=("$cross" "${common[@]}" "${arch[@]}" "${opts[@]}" -I"$out")
    libs=("$out/common/"*.o "$out/$kind.o" -static -pthread -Wl,--gc-sections)
    "${arm[@]}" "$root/workload.c" "${libs[@]}" \
        -Wl,--wrap=skr_aarch64_emit_machine,--wrap=skr_native_code_execute_machine,--wrap=skr_machine_ram_span \
        -o "$out/$kind"
    "${arm[@]}" tests/x64_native_fixed_cache_lookahead.c tests/x64_native_fixed_cache_arena.c \
        "${libs[@]}" -Wl,--wrap=skr_machine_ram_span -o "$out/lookahead-$kind"
    "${arm[@]}" tests/x64_native_fixed_cache_bounds.c "${libs[@]}" -o "$out/bounds-$kind"
    for test in "$kind" "lookahead-$kind" "bounds-$kind"; do
        qemu-aarch64 -cpu cortex-a57 "$out/$test" >"$out/$test.txt"
    done
done
cd "$out"
python3 -B "$root/summarize.py" >result.json
if [[ -f "$root/result.json" ]]; then cmp result.json "$root/result.json"; fi
cat result.json
