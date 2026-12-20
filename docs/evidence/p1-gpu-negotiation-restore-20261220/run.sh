#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
if [ "$(nice)" -lt 18 ]; then exec nice -n 18 sh "$0" "$@"; fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "${1:-$here/../../..}"
cold=docs/evidence/p1-cold-gpu-20261220/gpu_cold.c
sha256sum -c --quiet "$here/sources.sha256"
tmp=$(mktemp -d "$here/.trial.XXXXXXXX")
trap 'rm -f -- "$tmp/probe" "$tmp/cold_fixture.h"; rmdir -- "$tmp"' EXIT
export TMPDIR="$tmp"
# Adapt the pinned prior test in a disposable header. Only fixture code is
# parameterized. The model and transport are compiled directly from source.
sed -e 's/^int main(void)/int prior_fixture_main(void)/' \
    -e 's/host_quiet(const Trial \*t)/host_quiet(const Trial *t,unsigned resets)/' \
    -e 's/m->resets || m->cursors/m->resets!=resets || m->cursors/' \
    -e 's/host_quiet(t)/host_quiet(t,0)/' \
    -e 's/contract(const Trial \*t)/contract(const Trial *t,unsigned events)/' \
    -e 's/d->events!=1)/d->events!=events)/' \
    -e 's/contract(t)/contract(t,1)/' \
    -e 's/uint32_t version=1/uint32_t version=0/' \
    -e 's/if (d->backend.capset(d->backend.context,/Mock probe={0}; if (d->backend.capset(\&probe,/' \
    "$cold" > "$tmp/cold_fixture.h"
printf 'nice=%s\n' "$(nice)"
cc --version | head -n 1
(cd "$here" && sha256sum run.sh negotiation.c sources.sha256)
for mode in regular submits backing quota sanitized "${2:-arm}"; do
    compiler=cc
    set -- -O2
    case "$mode" in
      regular) ;;
      submits) set -- "$@" -DSKR_DIAGNOSTIC_GPU_SUBMITS=1 ;;
      backing) set -- "$@" -DSKR_DIAGNOSTIC_GPU_SUBMITS=1 -DSKR_DIAGNOSTIC_GPU_BACKING=1 ;;
      quota|sanitized|arm)
        case "$mode" in
          sanitized) set -- -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie ;;
          arm) compiler=aarch64-linux-gnu-gcc; set -- -O2 -mcpu=cortex-a57 -static ;;
        esac
        set -- "$@" -DSKR_DIAGNOSTIC_GPU_SUBMITS=1 -DSKR_DIAGNOSTIC_GPU_BACKING=1 \
            -DSKR_VIRTIO_GPU_SG_LIMIT_BYTES=33554432 ;;
      skip-arm) continue ;;
      *) exit 2 ;;
    esac
    printf 'mode=%s\n' "$mode"
    "$compiler" -std=c11 -Wall -Wextra -Wpedantic -Werror -UNDEBUG \
       -Iinclude -Isource -Itests -Itools/linux -Itools/virgl -I"$tmp" "$@" \
       "$here/negotiation.c" source/virtio_mmio.c source/virtio_block.c \
       source/virtio_split.c source/machine.c source/x64_pic8259.c \
       -Wl,--wrap=skr_machine_map_mmio -o "$tmp/probe"
    if [ "$mode" = arm ]; then
        qemu-aarch64 -cpu cortex-a57 "$tmp/probe"
    else
        "$tmp/probe"
    fi
done
