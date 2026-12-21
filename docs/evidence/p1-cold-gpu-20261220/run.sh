#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "${1:-$here/../../..}" && pwd)
cd "$root"
base=b419968c71bd9420899c24bbfaaba47643a986a8
inputs="tests/virtio_gpu_regression.c tests/virtio_gpu_fixture.h source/virtio_gpu.c source/virtio_split.c source/virtio_block.c source/virtio_mmio.c source/machine.c source/x64_pic8259.c source/linux_direct_sha256.h include/skrillex/machine.h include/skrillex/virtio_split.h include/skrillex/virtio_block.h include/skrillex/virtio_mmio.h include/skrillex/virtio_gpu.h include/skrillex/x64_pic8259.h tools/virgl/virtio_gpu_virgl.h tools/linux/replay_gpu.h tools/linux/replay_gpu.c tools/linux/replay.c"
printf 'base=%s\n' "$base"
inputs="$inputs include/skrillex/x64_interrupt.h include/skrillex/x64_lapic.h include/skrillex/x64_mmu.h tools/virgl/virtio_gpu_virgl.c tools/virgl/egl_device.h"
for f in $inputs; do
    [ "$(git rev-parse "$base:$f")" = "$(git hash-object --no-filters "$f")" ] || {
        printf 'Source differs from base: %s\n' "$f" >&2; exit 1
    }
done
cc --version | head -n 1
(cd "$here" && sha256sum gpu_cold.c)
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe"; rmdir -- "$tmp"' EXIT
for mode in regular diagnostic sanitized arm; do
    compiler=cc
    case "$mode" in
      regular) set -- -O2 ;;
      diagnostic) set -- -O2 -DSKR_DIAGNOSTIC_GPU_SUBMITS ;;
      sanitized) set -- -O1 -DSKR_DIAGNOSTIC_GPU_SUBMITS -fsanitize=undefined,address -fno-sanitize-recover=all ;;
      arm) compiler=aarch64-linux-gnu-gcc; set -- -O2 -DSKR_DIAGNOSTIC_GPU_SUBMITS -mcpu=cortex-a57 -static ;;
    esac
    "$compiler" -std=c11 -Wall -Wextra -Wpedantic -Werror -UNDEBUG -Iinclude -Isource -Itests \
        -Itools/linux -Itools/virgl "$@" "$here/gpu_cold.c" source/virtio_mmio.c \
        source/virtio_block.c source/virtio_split.c source/machine.c source/x64_pic8259.c \
        -Wl,--wrap=skr_machine_map_mmio -o "$tmp/probe"
    printf 'mode=%s\n' "$mode"
    if [ "$mode" = arm ]; then
        qemu-aarch64 -cpu cortex-a57 "$tmp/probe"
    else
        "$tmp/probe"
    fi
done
