#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# A fresh build avoids reusing objects built with different sanitizer flags.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
# This is a standalone qualification, not a recursive make invocation.
# Inherited dry-run, touch or ignore-errors flags can otherwise report success
# without executing a single regression. Do not inherit injected makefiles.
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKEFILES
build=$(mktemp -d "${TMPDIR:-/tmp}/skrillex-virtio.XXXXXXXX")
trap 'rm -rf -- "$build"' EXIT
trap 'exit 1' HUP INT TERM
make -j "${JOBS:-2}" BUILD_DIR="$build" \
    CFLAGS='-O1 -g -UNDEBUG -fsanitize=undefined -fno-sanitize-recover=all' \
    LDFLAGS='-fsanitize=undefined -fno-sanitize-recover=all' \
    check-virtio-host
