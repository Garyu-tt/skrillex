#!/bin/sh
# Synthetic preflight only: no guest execution or private checkpoint needed.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
src=$work/source
inputs=$work/inputs
mkdir -p "$src/evidence" "$inputs"
printf 'fixture\n' > "$inputs/bzImage"
printf 'snapshot\n' > "$work/snapshot"
(cd "$inputs"; sha256sum bzImage) > "$src/evidence/INPUT-SHA256SUMS"
sha256sum "$work/snapshot" > "$src/evidence/CHECKPOINT-SHA256SUMS"
printf 'ignored.o\n' > "$src/.gitignore"
printf 'original\n' > "$src/tracked"
printf 'diagnostic-build/linux-replay:\n\t@echo PREFLIGHT_REACHED_MAKE\n\t@false\n' > "$src/Makefile"
git -C "$src" init -q
git -C "$src" add .
git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
pin=$(git -C "$src" rev-parse HEAD)
# Adapt only the fixed witness commit to the synthetic repository.
sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$pin/" "$here/reproduce-init.sh" > "$work/reproduce.sh"
invoke() {
    rc=0
    sh "$work/reproduce.sh" "$1" "$inputs" "${2:-$work/snapshot}" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
}
refuse() {
    invoke "$1"
    [ "$rc" -eq 4 ]
    [ ! -e "$work/results" ]
    grep -Fq "$2" "$work/stderr"
}
control() {
    invoke "$src" "${1:-$work/snapshot}"
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    rm -rf -- "$work/results"
}
control
for flag in assume-unchanged skip-worktree; do
    git -C "$src" update-index --"$flag" tracked
    printf 'modified\n' > "$src/tracked"
    refuse "$src" 'Source index must not hide tracked files'
    [ "$(cat "$src/tracked")" = modified ]
    git -C "$src" update-index --no-"$flag" tracked
    git -C "$src" checkout -- tracked
    control
done
# Combined flags use lowercase s in ls-files -v; test even unmodified bytes.
git -C "$src" update-index --assume-unchanged tracked
git -C "$src" update-index --skip-worktree tracked
[ "$(git -C "$src" ls-files -v -- tracked)" = 's tracked' ]
refuse "$src" 'Source index must not hide tracked files'
[ "$(cat "$src/tracked")" = original ]
printf 'modified\n' > "$src/tracked"
refuse "$src" 'Source index must not hide tracked files'
[ "$(cat "$src/tracked")" = modified ]
git -C "$src" update-index --no-skip-worktree tracked
git -C "$src" update-index --no-assume-unchanged tracked
git -C "$src" checkout -- tracked
control
refuse "$src/evidence" 'Source must be the worktree root'
for name in untracked ignored.o; do
    touch "$src/$name"
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ -f "$src/$name" ]
    rm -- "$src/$name"
done
printf 'modified\n' > "$src/tracked"
refuse "$src" 'Source digest mismatch'
git -C "$src" checkout -- tracked
control
# Checkpoint digest depends on bytes, never the spelling of the pathname.
for name in 'snap\shot' 'snap
shot'; do
    cp "$work/snapshot" "$work/$name"
    control "$work/$name"
    printf 'changed\n' > "$work/$name"
    invoke "$src" "$work/$name"
    [ "$rc" -eq 3 ]
    grep -Fxq 'Checkpoint digest mismatch' "$work/stderr"
    [ ! -e "$work/results/build.log" ]
    [ "$(cat "$work/$name")" = changed ]
    rm -rf -- "$work/results"
    cp "$work/snapshot" "$work/$name"
    control "$work/$name"
done
mkdir "$work/checkpoint-dir"
invoke "$src" "$work/checkpoint-dir"
[ "$rc" -eq 3 ]
grep -Fxq 'Checkpoint must be a regular file' "$work/stderr"
[ ! -e "$work/results/build.log" ]
rm -rf -- "$work/results"
control
printf 'PASS: eleven refusals, ten clean preflight controls\n'
