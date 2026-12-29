#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Differential test of skrillex-run on an x86-64 build host with qemu-aarch64:
# the same static x86-64 program runs on the processor and under the runtime.
#   tests/runtime/run.sh <build-directory-with-aarch64/skrillex-run>
set -eu
build=${1:?build directory}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
here=$(dirname "$0")
cc -O2 -static -Wall -Werror "$here/process.c" -o "$work/process" -lm
cc -O2 -static -Wall -Werror "$here/code.c" -o "$work/code"
cc -O2 -static -Wall -Werror "$here/sse.c" -o "$work/sse"
cc -O2 -static -Wall -Werror "$here/sse_float.c" -o "$work/sse_float"
cc -O2 -static -Wall -Werror "$here/sse_packed.c" -o "$work/sse_packed"
cc -O2 -static -Wall -Werror "$here/flags.c" -o "$work/flags"
cc -O2 -static -Wall -Werror "$here/regflags.c" -o "$work/regflags"
cc -O2 -static -Wall -Werror "$here/atomics.c" -o "$work/atomics"
cc -O2 -static -Wall -Werror "$here/muldiv.c" -o "$work/muldiv"
cc -O2 -static -Wall -Werror "$here/bitscan.c" -o "$work/bitscan"
cc -O2 -static -Wall -Werror "$here/crossflags.c" -o "$work/crossflags"
cc -O2 -static -Wall -Werror "$here/shifts.c" -o "$work/shifts"
cc -O2 -static -Wall -Werror "$here/rewritten.c" -o "$work/rewritten"
cc -O2 -static -Wall -Werror "$here/runs.c" -o "$work/runs"
cc -O2 -static -Wall -Werror "$here/strings.c" -o "$work/strings"
cc -O2 -static -Wall -Werror "$here/varshift.c" -o "$work/varshift"
cc -O2 -static -pthread -Wall -Werror "$here/threads.c" -o "$work/threads"
cc -O2 -static -pthread -Wall -Werror "$here/signals.c" -o "$work/signals"
cc -O2 -static -Wall -Werror "$here/races.c" -o "$work/races"
cc -O2 -pthread -Wall -Werror "$here/threads.c" -o "$work/threads_dynamic"
# SKRILLEX_RUN_ARGS=--core=<build>/aarch64/skrillex-core.elf tests the image.
run="${QEMU_AARCH64:-qemu-aarch64} $build/aarch64/skrillex-run ${SKRILLEX_RUN_ARGS:-}"
failed=0
check() { # name, command...
    name=$1; shift
    set +e
    "$@" >"$work/native.out" 2>/dev/null; native=$?
    SKRT=yes timeout 600 $run "$@" >"$work/run.out" 2>"$work/run.err"; got=$?
    set -e
    if [ "$native" = "$got" ] && cmp -s "$work/native.out" "$work/run.out"; then
        echo "$name PASS"
    else
        echo "$name FAIL: status $got, expected $native"
        diff "$work/native.out" "$work/run.out" | head -20 || true
        head -20 "$work/run.err"
        failed=1
    fi
}
export SKRT=yes
check "static program: memory, files, processes" "$work/process" first
check "patched code and register transfers" "$work/code"
check "XMM moves and bitwise operations" "$work/sse"
check "SSE arithmetic, comparisons and conversions" "$work/sse_float"
check "SSE integer operations, shuffles and packed memory operands" "$work/sse_packed"
check "flags written and read in one block" "$work/flags"
check "registers and flags after random integer sequences" "$work/regflags"
check "locked and exchange memory operations" "$work/atomics"
check "multiply and divide" "$work/muldiv"
check "BSF and BSR at every width, zero source included" "$work/bitscan"
check "flags carried between blocks" "$work/crossflags"
check "shifts by a constant, every width and count" "$work/shifts"
check "interpreted instructions rewritten in place" "$work/rewritten"
check "runs of accesses off one register: boundaries, faults, code" "$work/runs"
check "string fills and copies: widths, boundaries, overlap, faults, code" "$work/strings"
check "shifts by CL, double shifts and their flags" "$work/varshift"
check "threads: create, join, mutex, condition, TLS, detach" "$work/threads"
check "threads in a dynamically linked program" "$work/threads_dynamic"
check "signals: delivery, frames, faults, masks, waits, processes" "$work/signals"
check "signals around sleeping calls and mask changes" "$work/races"
check "exec of a dynamic program" "$work/process" first exec
check "dynamic shell pipeline" /bin/sh -c 'echo hi | tr a-z A-Z; for i in 1 2 3; do echo n=$i; done'
exit $failed
