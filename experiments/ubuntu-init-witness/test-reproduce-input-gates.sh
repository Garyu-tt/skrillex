#!/bin/sh
# Synthetic input integrity and results isolation; never execute a guest.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
src=$work/source
inputs=$work/inputs
out=$work/results
mkdir -p "$src/evidence" "$inputs"
printf 'kernel fixture\n' > "$inputs/bzImage"
printf 'initramfs fixture\n' > "$inputs/initramfs.gz"
printf 'checkpoint fixture\n' > "$work/snapshot"
(cd "$inputs"; sha256sum bzImage initramfs.gz) > "$src/evidence/INPUT-SHA256SUMS"
sha256sum "$work/snapshot" > "$src/evidence/CHECKPOINT-SHA256SUMS"
printf 'diagnostic-build/linux-replay:\n\t@echo PREFLIGHT_REACHED_MAKE\n\t@false\n' > "$src/Makefile"
git -C "$src" init -q
git -C "$src" add .
git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
pin=$(git -C "$src" rev-parse HEAD)
sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$pin/" "$here/reproduce-init.sh" > "$work/reproduce.sh"
invoke() {
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$1" > "$work/stdout" 2> "$work/stderr" || rc=$?
}
clean_control() {
    invoke "$out"
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$out/build.log"
    rm -rf -- "$out"
}
clean_control
for name in bzImage initramfs.gz; do
    cp "$inputs/$name" "$work/original"
    for mode in corrupt missing; do
        if [ "$mode" = corrupt ]; then
            printf 'changed\n' > "$inputs/$name"
        else
            rm -- "$inputs/$name"
        fi
        invoke "$out"
        [ "$rc" -ne 0 ]
        [ -d "$out" ] && [ ! -e "$out/build.log" ] && [ ! -e "$out/serial.log" ]
        if [ "$mode" = corrupt ]; then
            [ "$(cat "$inputs/$name")" = changed ]
        else
            [ ! -e "$inputs/$name" ]
        fi
        rm -rf -- "$out"
        cp "$work/original" "$inputs/$name"
        clean_control
    done
done
invoke "$src/results"
[ "$rc" -eq 2 ]
[ ! -e "$src/results" ]
grep -Fq 'Results must be outside the source checkout' "$work/stderr"
mkdir "$out"
printf 'keep\n' > "$out/sentinel"
invoke "$out"
[ "$rc" -ne 0 ]
[ "$(cat "$out/sentinel")" = keep ]
[ ! -e "$out/build.log" ]
rm -rf -- "$out"
clean_control
[ -z "$(git -C "$src" status --porcelain=v1 --untracked-files=all --ignored)" ]
(cd "$inputs"; sha256sum -c "$src/evidence/INPUT-SHA256SUMS")
printf 'PASS: six refusals, six clean preflight controls\n'
