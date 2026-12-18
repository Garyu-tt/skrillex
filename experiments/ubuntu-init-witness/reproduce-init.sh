#!/bin/sh
set -eu
if [ "$#" -ne 4 ]; then
    echo "usage: $0 SOURCE_DIRECTORY INPUTS_DIRECTORY SNAPSHOT RESULTS_DIRECTORY" >&2
    exit 2
fi
# Do not let an inherited Git environment redirect repository identity or index checks.
local_git_vars=$(git rev-parse --local-env-vars) || { echo 'Source Git override list could not be read' >&2; exit 4; }
for name in $local_git_vars; do
    if printenv "$name" >/dev/null; then
        echo "Source verification requires an unset Git override: $name" >&2
        exit 4
    fi
done
# Preserve trailing newline bytes in canonical directory paths.
src=$(CDPATH= cd -- "$1" && pwd -P && printf .) || { echo 'Source directory could not be resolved' >&2; exit 4; }
src=${src%??}
inputs=$(CDPATH= cd -- "$2" && pwd -P && printf .) || { echo 'Inputs directory could not be resolved' >&2; exit 3; }
inputs=${inputs%??}
# Preserve trailing newline bytes in the canonical checkpoint path.
snapshot=$(realpath -e -- "$3" 2>/dev/null && printf .) || { echo 'Checkpoint path could not be resolved' >&2; exit 3; }
snapshot=${snapshot%??}
out=$(realpath -m -- "$4" && printf .) || { echo 'Results path could not be resolved' >&2; exit 2; }
out=${out%??}
root=$(git -C "$src" rev-parse --show-toplevel && printf .) || { echo 'Source must be the worktree root' >&2; exit 4; }
root=${root%??}
[ "$root" = "$src" ] || { echo 'Source must be the worktree root' >&2; exit 4; }
# Replacement refs can change the tree named by the pinned commit without changing HEAD.
replace_refs=$(git -C "$src" for-each-ref --format='%(refname)' refs/replace/) || { echo 'Source replacement refs could not be read' >&2; exit 4; }
[ -z "$replace_refs" ] || { echo 'Source checkout must not contain Git replacement refs' >&2; exit 4; }
# Index flags can suppress working-tree modifications from both diff and status.
# Do not trust a configured filesystem monitor to report changed paths.
index_entries=$(git -C "$src" -c core.fsmonitor=false ls-files -v) || { echo 'Source index could not be read' >&2; exit 4; }
if printf '%s\n' "$index_entries" | grep -q '^[a-zS] '; then
    echo 'Source index must not hide tracked files' >&2
    exit 4
fi
commit=$(git -C "$src" rev-parse --verify HEAD) || { echo 'Source digest mismatch' >&2; exit 4; }
[ "$commit" = aa5d3d7818b006df47593e1ffb6346739e8af259 ]  || { echo 'Source digest mismatch' >&2; exit 4; }
# Compare actual checkout bytes with pinned blobs before Git applies attributes or
# clean filters. This SHA-1 repository uses SHA-1 object IDs, not file digests.
# Isolate both Python checks from ambient PYTHONPATH, user site and PYTHONOPTIMIZE.
python3 -I -B - "$src" "$commit" <<'PY' || { echo 'Source digest mismatch' >&2; exit 4; }
import hashlib
import os
import stat
import subprocess
import sys

root = os.fsencode(sys.argv[1])
tree = subprocess.check_output(['git', '-C', sys.argv[1], 'ls-tree', '-rz', sys.argv[2]])
for entry in tree.split(b'\0'):
    if not entry:
        continue
    metadata, name = entry.split(b'\t', 1)
    mode, kind, expected = metadata.split()
    path = os.path.join(root, name)
    parent = os.path.dirname(path)
    while parent != root:
        if not stat.S_ISDIR(os.lstat(parent).st_mode):
            sys.exit(1)
        parent = os.path.dirname(parent)
    if kind != b'blob':
        sys.exit(1)
    actual_mode = os.lstat(path).st_mode
    digest = hashlib.sha1()
    if mode == b'120000' and stat.S_ISLNK(actual_mode):
        data = os.readlink(path)
        digest.update(b'blob %d\0' % len(data))
        digest.update(data)
    elif mode in (b'100644', b'100755') and stat.S_ISREG(actual_mode):
        if bool(actual_mode & stat.S_IXUSR) != (mode == b'100755'):
            sys.exit(1)
        with open(path, 'rb') as source:
            digest.update(b'blob %d\0' % os.fstat(source.fileno()).st_size)
            for block in iter(lambda: source.read(65536), b''):
                digest.update(block)
    else:
        sys.exit(1)
    if digest.hexdigest().encode('ascii') != expected:
        sys.exit(1)
PY
# Do not let a read-only preflight refresh the caller’s index stat cache.
git -C "$src" -c diff.autoRefreshIndex=false -c core.fsmonitor=false -c core.trustctime=true -c core.checkStat=default -c core.filemode=true -c core.symlinks=true -c core.autocrlf=false -c core.eol=lf diff --quiet HEAD || {
    rc=$?
    if [ "$rc" -eq 1 ]; then
        echo 'Source digest mismatch' >&2
    else
        echo 'Source diff could not be read' >&2
    fi
    exit 4
}
# A clean tracked diff alone permits stale ignored build objects and untracked sources.
source_status=$(git --no-optional-locks -C "$src" -c core.fsmonitor=false -c core.trustctime=true -c core.checkStat=default -c core.filemode=true -c core.symlinks=true -c core.autocrlf=false -c core.eol=lf -c core.ignoreCase=false status --porcelain=v1 --untracked-files=all --ignored) || { echo 'Source status could not be read' >&2; exit 4; }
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
) || { echo 'Input digest verification failed' >&2; exit 3; }
expected=$(awk 'NR==1{print $1}' "$src/evidence/CHECKPOINT-SHA256SUMS") || { echo 'Checkpoint digest manifest could not be read' >&2; exit 3; }
# Equality is only meaningful for a canonical SHA-256 token. Refuse a
# successful but malformed manifest read before invoking the checkpoint hash.
case "$expected" in
    *[!0123456789abcdef]*) echo 'Checkpoint digest mismatch' >&2; exit 3 ;;
esac
[ "${#expected}" -eq 64 ] || { echo 'Checkpoint digest mismatch' >&2; exit 3; }
# Hash stdin to avoid filename-dependent escaping and preserve hash-command failure.
[ -f "$snapshot" ] || { echo 'Checkpoint must be a regular file' >&2; exit 3; }
# Append a marker only on success so command substitution retains the final LF.
actual=$(sha256sum < "$snapshot" && printf '.') || { echo 'Checkpoint digest could not be read' >&2; exit 3; }
[ "$actual" = "$expected  -
." ] || { echo 'Checkpoint digest mismatch' >&2; exit 3; }
# Reserve the fresh results directory only after all input checks pass.
# Reserve the requested leaf, not the resolved target of an existing dangling link.
mkdir -- "$4" || { echo 'Results directory could not be reserved' >&2; exit 2; }
flags='-O2 -std=c11 -Wall -Wextra -Werror -Wpedantic -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87 -DSKR_DIAGNOSTIC_TRAMPOLINE_RAM -DSKR_DIAGNOSTIC_LONG_REPLAY -DSKR_DIAGNOSTIC_SAMPLE_LATE -DSKR_DIAGNOSTIC_LATE_PIT_DIVISOR=8 -DSKR_DIAGNOSTIC_UART_TX_IRQ'
# Integrate the fresh-build witness: do not inherit GNU Make control options.
# Preserve the allocator's record framing before accepting ownership.
build_record=$(mktemp -d "$src/.witness-build.XXXXXXXX" && printf .) || exit $?
build_record_suffix='
.'
case "$build_record" in
    *"$build_record_suffix") build_path=${build_record%"$build_record_suffix"} ;;
    *) echo 'Private build allocator returned an invalid path' >&2; exit 1 ;;
esac
# Do not arm cleanup or invoke Make on an unrelated allocator result.
case "$build_path" in
    "$src"/.witness-build.????????) ;;
    *) echo 'Private build allocator returned an invalid path' >&2; exit 1 ;;
esac
suffix=$(basename -- "$build_path")
case "$suffix" in
    .witness-build.????????) ;;
    *) echo 'Private build allocator returned an invalid path' >&2; exit 1 ;;
esac
case "${suffix#.witness-build.}" in
    *[!a-zA-Z0-9]*) echo 'Private build allocator returned an invalid path' >&2; exit 1 ;;
esac
if [ -L "$build_path" ] || [ ! -d "$build_path" ]; then
    echo 'Private build allocator did not return a real directory' >&2
    exit 1
fi
# Do not take ownership of a populated allocator result. A constant marker
# avoids ambiguity from filenames containing only whitespace or newlines.
if ! entries=$(find "$build_path" -mindepth 1 -maxdepth 1 -printf x -quit) || [ -n "$entries" ]; then
    echo 'Private build allocator did not return an empty directory' >&2
    exit 1
fi
build=${build_path##*/}
trap 'rm -rf -- "$build_path"' 0
trap 'exit 1' HUP INT TERM
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKEFILES MAKELEVEL
# Use the pinned recipe's include and linker flags, not ambient build options.
# Use the pinned Makefile default compiler, not an inherited CC override.
unset CC CPPFLAGS LDFLAGS
# GCC-compatible compilers also inherit include search paths directly.
unset CPATH C_INCLUDE_PATH
# Prevent inherited GCC installation and compiler/linker search paths from
# selecting different subprograms or libraries for the pinned recipe.
# GCC_COMPARE_DEBUG can force a second compilation with ambient options.
unset GCC_EXEC_PREFIX COMPILER_PATH LIBRARY_PATH GCC_COMPARE_DEBUG
# GNU ld uses LD_RUN_PATH as an implicit runtime library search path and
# GNUTARGET as its default input object format.
unset LD_RUN_PATH GNUTARGET
# GCC dependency-output variables can write to unrelated files during the build.
unset DEPENDENCIES_OUTPUT SUNPRO_DEPENDENCIES
make -C "$src" -j3 BUILD_DIR="$build" CFLAGS="$flags" "$build/linux-replay" > "$out/build.log" 2>&1
# A build must not replace the temporary directory with an alias.
if [ -L "$build_path" ] || [ ! -d "$build_path" ]; then
    : > "$out/serial.log"
    echo 'Replay build directory must be a real directory' > "$out/replay.log"
    exit 1
fi
# A fresh build must produce its replay executable, not alias another file.
if [ -L "$build_path/linux-replay" ]; then
    : > "$out/serial.log"
    echo 'Replay build artifact must not be a symbolic link' > "$out/replay.log"
    exit 1
fi
if [ ! -f "$build_path/linux-replay" ] || [ ! -x "$build_path/linux-replay" ] || [ ! -s "$build_path/linux-replay" ]; then
    : > "$out/serial.log"
    echo 'Replay build artifact must be a nonempty executable regular file' > "$out/replay.log"
    exit 1
fi
# A regular artifact must not share its inode with a pre-existing file.
if [ -f "$build_path/linux-replay" ]; then
    if ! links=$(stat -c %h -- "$build_path/linux-replay" && printf .) || [ "$links" != '1
.' ]; then
        : > "$out/serial.log"
        echo 'Replay build artifact must have exactly one hard link' > "$out/replay.log"
        exit 1
    fi
fi
rc=0
"$build_path/linux-replay" "$inputs/bzImage" "$inputs/initramfs.gz" 512 3110000000 reference --resume-local="$snapshot" > "$out/serial.log" 2> "$out/replay.log" || rc=$?
[ "$rc" -eq 3 ]
python3 -I -B "$src/verify_init_witness.py" "$inputs/initramfs.gz" "$out/serial.log" --expect confirmed
cmp "$src/evidence/serial.log" "$out/serial.log"
cmp "$src/evidence/replay.log" "$out/replay.log"
# Clean the private build before publishing successful replay evidence.
rm -rf -- "$build_path"
# The success-evidence boundary requires the actual path to be gone,
# not merely a successful cleanup exit status. Keep the EXIT trap armed
# on failure so it can retry cleanup without publishing evidence.
if [ -e "$build_path" ] || [ -L "$build_path" ]; then
    echo 'Replay build cleanup did not remove its path' >&2
    exit 1
fi
trap - 0
# Publish the complete checksum manifest atomically; a failing hash must not
# leave a partial file under the success-evidence name.
(
    cd "$out"
    manifest=$(mktemp .RESULT-SHA256SUMS.XXXXXXXX)
    # Never redirect output or arm cleanup on an unrelated allocator result.
    case "$manifest" in
        .RESULT-SHA256SUMS.????????) ;;
        *) echo 'Result manifest allocator returned an invalid path' >&2; exit 1 ;;
    esac
    case "${manifest#.RESULT-SHA256SUMS.}" in
        *[!a-zA-Z0-9]*) echo 'Result manifest allocator returned an invalid path' >&2; exit 1 ;;
    esac
    if [ -L "$manifest" ] || [ ! -f "$manifest" ] || [ -s "$manifest" ]; then
        echo 'Result manifest allocator did not return an empty regular file' >&2
        exit 1
    fi
    link_count_record='1
.'
    if ! manifest_links=$(stat -c %h -- "$manifest" && printf .) || [ "$manifest_links" != "$link_count_record" ]; then
        echo 'Result manifest allocator did not return a singly linked file' >&2
        exit 1
    fi
    trap 'rm -f -- "$manifest"' 0
    trap 'exit 1' HUP INT TERM
    sha256sum build.log serial.log replay.log > "$manifest"
    # A successful exit alone does not establish that all three records exist.
    # Require all three newline-terminated records, not an unterminated last line.
    if ! manifest_lines=$(wc -l < "$manifest") || [ "$manifest_lines" != 3 ] || ! LC_ALL=C awk '
        BEGIN { name[1]="build.log"; name[2]="serial.log"; name[3]="replay.log" }
        NR > 3 || length($0) != 66 + length(name[NR]) ||
        substr($0,1,64) ~ /[^0-9a-f]/ ||
        substr($0,65) != "  " name[NR] { bad=1 }
        END { exit (bad || NR != 3) }
    ' "$manifest"; then
        echo 'Result manifest hash output incomplete or invalid' >&2
        exit 1
    fi
    # A well-formed record set can still contain incorrect digests.
    if ! sha256sum --check --strict "$manifest" > /dev/null; then
        echo 'Result manifest digest verification failed' >&2
        exit 1
    fi
    # Inode identity alone cannot detect a mover that alters the file in place.
    digest_suffix='
.'
    if ! expected_manifest_digest=$(sha256sum < "$manifest" && printf .); then
        echo 'Result manifest digest verification failed' >&2
        exit 1
    fi
    case "$expected_manifest_digest" in
        *"  -$digest_suffix") manifest_hash=${expected_manifest_digest%"  -$digest_suffix"} ;;
        *) echo 'Result manifest digest verification failed' >&2; exit 1 ;;
    esac
    case "$manifest_hash" in
        *[!0123456789abcdef]*) echo 'Result manifest digest verification failed' >&2; exit 1 ;;
    esac
    if [ "${#manifest_hash}" -ne 64 ]; then
        echo 'Result manifest digest verification failed' >&2
        exit 1
    fi
    # A successful rename must publish the verified file, not a substitute.
    identity_suffix='
.'
    if ! manifest_identity=$(stat -c '%d:%i' -- "$manifest" && printf .); then
        echo 'Result manifest identity unavailable' >&2
        exit 1
    fi
    # Preserve the single newline from GNU stat instead of stripping framing.
    case "$manifest_identity" in
        *"$identity_suffix") identity_value=${manifest_identity%"$identity_suffix"};;
        *) echo 'Result manifest identity unavailable' >&2; exit 1;;
    esac
    # Equality of two malformed stat responses is not an inode identity.
    case "$identity_value" in
        *[!0-9:]*|:*|*:|*:*:*) echo 'Result manifest identity unavailable' >&2; exit 1;;
        *:*) ;;
        *) echo 'Result manifest identity unavailable' >&2; exit 1;;
    esac
    mv -T -- "$manifest" RESULT-SHA256SUMS
    if [ -e "$manifest" ] || [ -L "$manifest" ] || [ -L RESULT-SHA256SUMS ] || [ ! -f RESULT-SHA256SUMS ]; then
        echo 'Result manifest publication did not complete' >&2
        exit 1
    fi
    # The final entry must still have exclusive ownership after the rename.
    if ! manifest_links=$(stat -c %h -- RESULT-SHA256SUMS && printf .) || [ "$manifest_links" != "$link_count_record" ]; then
        echo 'Result manifest publication did not complete' >&2
        exit 1
    fi
    if ! published_identity=$(stat -c '%d:%i' -- RESULT-SHA256SUMS && printf .) || [ "$published_identity" != "$manifest_identity" ]; then
        echo 'Result manifest publication did not complete' >&2
        exit 1
    fi
    if ! published_manifest_digest=$(sha256sum < RESULT-SHA256SUMS && printf .) || [ "$published_manifest_digest" != "$expected_manifest_digest" ]; then
        echo 'Result manifest publication did not complete' >&2
        exit 1
    fi
    # Recheck referenced logs after publishing the verified manifest.
    if ! sha256sum --check --strict RESULT-SHA256SUMS > /dev/null; then
        echo 'Result manifest publication did not complete' >&2
        exit 1
    fi
    # The temporary name no longer exists after successful publication.
    trap - 0
)
