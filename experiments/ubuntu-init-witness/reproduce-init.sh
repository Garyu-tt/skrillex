#!/bin/sh
set -eu
if [ "$#" -ne 4 ]; then
    echo "usage: $0 SOURCE_DIRECTORY INPUTS_DIRECTORY SNAPSHOT RESULTS_DIRECTORY" >&2
    exit 2
fi
src=$(cd "$1" && pwd -P)
inputs=$(cd "$2" && pwd -P)
snapshot=$(realpath "$3")
out=$(realpath -m "$4")
mkdir "$out"
(
    cd "$inputs"
    sha256sum -c "$src/evidence/INPUT-SHA256SUMS"
)
expected=$(awk 'NR==1{print $1}' "$src/evidence/CHECKPOINT-SHA256SUMS")
actual=$(sha256sum "$snapshot" | awk '{print $1}')
[ "$expected" = "$actual" ] || { echo 'Checkpoint digest mismatch' >&2; exit 3; }
commit=$(git -C "$src" rev-parse HEAD)
[ "$commit" = aa5d3d7818b006df47593e1ffb6346739e8af259 ] &&
git -C "$src" diff --quiet HEAD || { echo 'Source digest mismatch' >&2; exit 4; }
flags='-O2 -std=c11 -Wall -Wextra -Werror -Wpedantic -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87 -DSKR_DIAGNOSTIC_TRAMPOLINE_RAM -DSKR_DIAGNOSTIC_LONG_REPLAY -DSKR_DIAGNOSTIC_SAMPLE_LATE -DSKR_DIAGNOSTIC_LATE_PIT_DIVISOR=8 -DSKR_DIAGNOSTIC_UART_TX_IRQ'
# A fixed build directory can reuse a stale binary (including under make -n).
# Build into a fresh, private directory; retain only the evidence logs.
build_path=$(mktemp -d "$src/.witness-build.XXXXXXXX")
build=${build_path##*/}
trap 'rm -rf -- "$build_path"' 0
trap 'exit 1' HUP INT TERM
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES
make -C "$src" -j3 BUILD_DIR="$build" CFLAGS="$flags" "$build/linux-replay" > "$out/build.log" 2>&1
rc=0
"$build_path/linux-replay" "$inputs/bzImage" "$inputs/initramfs.gz" 512 3110000000 reference --resume-local="$snapshot" > "$out/serial.log" 2> "$out/replay.log" || rc=$?
[ "$rc" -eq 3 ]
python3 -B "$src/verify_init_witness.py" "$inputs/initramfs.gz" "$out/serial.log" --expect confirmed
cmp "$src/evidence/serial.log" "$out/serial.log"
cmp "$src/evidence/replay.log" "$out/replay.log"
(cd "$out"; sha256sum build.log serial.log replay.log > RESULT-SHA256SUMS)
