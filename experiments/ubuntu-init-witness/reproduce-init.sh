#!/bin/sh
set -eu
if [ "$#" -ne 4 ]; then
    echo "usage: $0 SOURCE_DIRECTORY INPUTS_DIRECTORY SNAPSHOT RESULTS_DIRECTORY" >&2
    exit 2
fi
# Do not let an inherited Git environment redirect repository identity or index checks.
local_git_vars=$(git rev-parse --local-env-vars)
for name in $local_git_vars; do
    if printenv "$name" >/dev/null; then
        echo "Source verification requires an unset Git override: $name" >&2
        exit 4
    fi
done
# Preserve trailing newline bytes in canonical directory paths.
src=$(CDPATH= cd -- "$1" && pwd -P && printf .)
src=${src%??}
inputs=$(CDPATH= cd -- "$2" && pwd -P && printf .)
inputs=${inputs%??}
# Preserve trailing newline bytes in the canonical checkpoint path.
snapshot=$(realpath -e -- "$3" && printf .)
snapshot=${snapshot%??}
out=$(realpath -m -- "$4" && printf .)
out=${out%??}
root=$(git -C "$src" rev-parse --show-toplevel && printf .)
root=${root%??}
[ "$root" = "$src" ] || { echo 'Source must be the worktree root' >&2; exit 4; }
# Replacement refs can change the tree named by the pinned commit without changing HEAD.
replace_refs=$(git -C "$src" for-each-ref --format='%(refname)' refs/replace/)
[ -z "$replace_refs" ] || { echo 'Source checkout must not contain Git replacement refs' >&2; exit 4; }
# Index flags can suppress working-tree modifications from both diff and status.
# Do not trust a configured filesystem monitor to report changed paths.
index_entries=$(git -C "$src" -c core.fsmonitor=false ls-files -v)
if printf '%s\n' "$index_entries" | grep -q '^[a-zS] '; then
    echo 'Source index must not hide tracked files' >&2
    exit 4
fi
commit=$(git -C "$src" rev-parse HEAD)
[ "$commit" = aa5d3d7818b006df47593e1ffb6346739e8af259 ] &&
git -C "$src" -c core.fsmonitor=false -c core.trustctime=true -c core.checkStat=default -c core.filemode=true -c core.symlinks=true diff --quiet HEAD || { echo 'Source digest mismatch' >&2; exit 4; }
# A clean tracked diff alone permits stale ignored build objects and untracked sources.
source_status=$(git -C "$src" -c core.fsmonitor=false -c core.trustctime=true -c core.checkStat=default -c core.filemode=true -c core.symlinks=true -c core.ignoreCase=false status --porcelain=v1 --untracked-files=all --ignored)
[ -z "$source_status" ] || { echo 'Source checkout must be fresh (including ignored files)' >&2; exit 4; }

case "$out/" in
    "$src/"*) echo 'Results must be outside the source checkout' >&2; exit 2 ;;
esac
# Refuse special input files before sha256sum can block or read a device.
for input in bzImage initramfs.gz; do
    [ -f "$inputs/$input" ] || { echo "Input must be a regular file: $input" >&2; exit 3; }
done
(
    cd "$inputs"
    sha256sum -c "$src/evidence/INPUT-SHA256SUMS"
)
expected=$(awk 'NR==1{print $1}' "$src/evidence/CHECKPOINT-SHA256SUMS")
# Hash stdin to avoid filename-dependent escaping and preserve hash-command failure.
[ -f "$snapshot" ] || { echo 'Checkpoint must be a regular file' >&2; exit 3; }
actual=$(sha256sum < "$snapshot") || { echo 'Checkpoint digest could not be read' >&2; exit 3; }
actual=${actual%% *}
[ "$expected" = "$actual" ] || { echo 'Checkpoint digest mismatch' >&2; exit 3; }
# Reserve the fresh results directory only after all input checks pass.
mkdir "$out"
flags='-O2 -std=c11 -Wall -Wextra -Werror -Wpedantic -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87 -DSKR_DIAGNOSTIC_TRAMPOLINE_RAM -DSKR_DIAGNOSTIC_LONG_REPLAY -DSKR_DIAGNOSTIC_SAMPLE_LATE -DSKR_DIAGNOSTIC_LATE_PIT_DIVISOR=8 -DSKR_DIAGNOSTIC_UART_TX_IRQ'
make -C "$src" -j3 BUILD_DIR=diagnostic-build CFLAGS="$flags" diagnostic-build/linux-replay > "$out/build.log" 2>&1
rc=0
"$src/diagnostic-build/linux-replay" "$inputs/bzImage" "$inputs/initramfs.gz" 512 3110000000 reference --resume-local="$snapshot" > "$out/serial.log" 2> "$out/replay.log" || rc=$?
[ "$rc" -eq 3 ]
python3 -B "$src/verify_init_witness.py" "$inputs/initramfs.gz" "$out/serial.log" --expect confirmed
cmp "$src/evidence/serial.log" "$out/serial.log"
cmp "$src/evidence/replay.log" "$out/replay.log"
(cd "$out"; sha256sum build.log serial.log replay.log > RESULT-SHA256SUMS)
