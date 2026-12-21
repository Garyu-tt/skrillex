#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Single CPU, single compiler invocation at a time. Never modify the source tree.
set -euo pipefail
umask 077
ulimit -c 0
ulimit -v 524288
test "$#" = 2 || { echo "usage: nice -n 19 taskset -c CPU bash build.sh LOCAL_REPO NEW_TEMP" >&2; exit 2; }
python3 -IB -c 'import os,sys; sys.exit(os.nice(0)!=19 or len(os.sched_getaffinity(0))!=1)'
repo=$(realpath "$1")
here=$(cd "$(dirname "$0")" && pwd -P)
mkdir -m 700 -- "$2"
out=$(realpath "$2")
export TMPDIR="$out"
lab="$repo/docs/evidence/p1-native18-skew-20261221"
sync="$repo/docs/evidence/p1-sync-ranges-20261220"
commit=8725ef5df3d32e8d699586880e7f425cba21dd72
tree=4296242fe3615e7777b647e2127fdd730509a739
read_git() { git -c safe.directory="$repo" --no-optional-locks -C "$repo" "$@"; }
[[ $(read_git rev-parse "$commit^{tree}") == "$tree" ]]
cd "$out"
mkdir base variant common
cp "$lab"/{flags.sh,workload.c,reverse.patch,result.json} "$sync/sync-ranges.patch" .
sha256sum --quiet -c - <<'PINS'
cb818f0112a5a982cb22c0647452220c08973194029fd91c1af1bb4834c6b38e  flags.sh
d6cb556114a2d12de4830f71ffcab93c3ae93f4f5a93d9aa2805c960f7d86874  workload.c
c866f5dc83114e8eeeeb7a35716b3a984c7081a5d4b0437994e791f97526314b  reverse.patch
bf86a3d4d0406a1e8f261c956b705399e80607625983bf7f06373cf2b0c07ab6  result.json
30a464266bca90784b17e73941839a40957e0566c19aac142ff1b3748ce207ac  sync-ranges.patch
PINS
source ./flags.sh
read_git archive --format=tar "$commit" include source 'tests/x64_native_fixed_cache*' \
   'tests/x64_paged*' >source.tar
for dir in base variant; do tar xf source.tar -C "$dir"; done
patch --batch --fuzz=0 -s -d variant -p1 <reverse.patch
cd base
sed '/^int main(void)/,$d' tests/x64_native_fixed_cache_diagnostics.c >"$out/diagnostics.inc"
for unit in "${units[@]}"; do
    if [[ $unit != native_code ]]; then
        "$cross" "${common[@]}" "${arch[@]}" -c "source/$unit.c" -o "$out/common/$unit.o"
    fi
done
"$cross" "${common[@]}" "${arch[@]}" -c source/native_code.c -o "$out/original-native.o"
for profile in original reverse; do
    opts=()
    if [[ $profile == reverse ]]; then
        cd "$out/variant"; opts=("${skew[@]}")
    else
        cd "$out/base"
    fi
    "$cross" "${common[@]}" "${arch[@]}" "${opts[@]}" -c source/x64_run.c -o "$out/$profile.o"
done
for dir in base variant; do
    patch --batch --fuzz=0 -s -d "$out/$dir" -p1 <"$out/sync-ranges.patch"
done
cd "$out/base"
"$cross" "${common[@]}" "${arch[@]}" -c source/native_code.c -o "$out/disabled-native.o"
cmp "$out/original-native.o" "$out/disabled-native.o"
"$cross" "${common[@]}" "${arch[@]}" -DSKR_DIAGNOSTIC_SYNC_RANGES=1 -c source/native_code.c -o "$out/ranges-native.o"
cd "$out"
bash "$here/check.sh" "$out"
