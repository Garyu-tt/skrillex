#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Only run the two test clients in an isolated, temporary X display.
set -euo pipefail
umask 077
if [[ $# != 5 ]]; then
    echo "Expected Skrillex checkout, .deb directory, client library directory, xmessage and unused output directory" >&2
    exit 2
fi
root=$(realpath "$1")
packages=$(realpath "$2")
lib=$(realpath "$3")
app=$(realpath "$4")
here=$(dirname "$(realpath "$0")")
mkdir -m 700 -- "$5"
out=$(realpath "$5")
core=${TEST_CORE:-2}
[[ $core =~ ^[0-9]+$ ]]
(cd "$here" && sha256sum --quiet -c SHA256SUMS)
(cd "$packages" && sha256sum --quiet -c "$here/packages.sha256")
(cd "$lib" && sha256sum --quiet -c "$here/client.sha256")
check_hash() {
    test "$(sha256sum < "$1" | cut -d' ' -f1)" = "$2"
}
check_hash "$app" ca83b8076654a9022a76a598bdbb23d30f6a02963b62cddf051aefe5d4a11bc4
check_hash /usr/bin/qemu-x86_64 01c5bf0e3ba75c5ba74f974a1ecd27892dce70ed99dd496935aac6cd81ef6568
check_hash /usr/bin/bwrap 523da3e7399044be5163aee6f57a77a6bef7454376e28f0a0627920bae1b76b6
cd "$out"
mkdir local original
while read -r hash file; do
    dpkg-deb -x "$packages/$file" local
done < "$here/packages.sha256"
while read -r hash file; do
    cp -L -- "$lib/$file" "original/$file"
done < "$here/client.sha256"
(cd original && sha256sum --quiet -c "$here/client.sha256")
build() {
    local commit=$1 tree=$2 name=$3
    test "$(git -C "$root" rev-parse "$commit^{tree}")" = "$tree"
    mkdir "$name"
    git -C "$root" archive "$commit" source include | tar -C "$name" -xf -
    nice -n 19 taskset -c "$core" gcc -static -std=c11 -O2 -Wall -Wextra -Werror \
      -D_GNU_SOURCE -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_PROBE_AMD64_V1 \
      -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_X87_SOFTFLOAT \
      -DSKR_X64_FIXED_CACHE_2WAY -DSKR_X64_FIXED_CACHE_DENSE \
      -I"$name/include" -I"$name/source" "$here/system.c" \
      "$name/source/x64_lift.c" "$name/source/usir.c" -o "$name/lift"
}
build c84b347c01184a3dbbba8d80ca5927938fd53df8 4d8f8d3e77996feb57293fb7e82d51b2f4163dee old
build 8725ef5df3d32e8d699586880e7f425cba21dd72 4296242fe3615e7777b647e2127fdd730509a739 current
ulimit -c 0
ulimit -t 25
ulimit -f 262144
ulimit -v 1572864
nice -n 19 taskset -c "$core" timeout 55s bwrap \
    --unshare-all --unshare-net --new-session --die-with-parent --clearenv \
    --setenv LC_ALL C --setenv HOME /tmp --setenv PATH /usr/bin \
    --ro-bind /usr/lib /usr/lib --ro-bind /usr/lib64 /usr/lib64 \
    --ro-bind /usr/share/xkeyboard-config-2 /usr/share/xkeyboard-config-2 \
    --ro-bind /usr/share/X11 /usr/share/X11 --ro-bind /usr/bin/python3 /usr/bin/python3 \
    --ro-bind /usr/bin/qemu-x86_64 /usr/bin/qemu-x86_64 --ro-bind /usr/bin/dash /usr/bin/sh \
    --symlink usr/lib /lib --symlink usr/lib64 /lib64 --symlink usr/bin /bin \
    --ro-bind "$out/local" /local --ro-bind "$out/local/usr/bin/xkbcomp" /usr/bin/xkbcomp \
    --ro-bind "$out/original" /original --ro-bind "$app" /usr/bin/xmessage \
    --ro-bind "$out/old/lift" /run/old --ro-bind "$out/current/lift" /run/lift \
    --ro-bind "$here/measure.py" /run/measure.py --tmpfs /tmp \
    --perms 01777 --dir /tmp/.X11-unix --dir /var/lib/xkb --dev /dev --proc /proc \
    --chdir /tmp /usr/bin/python3 -IB /run/measure.py </dev/null > result.json
python3 -IB "$here/compare.py" "$here/result.json" result.json
