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
    sh "$work/reproduce.sh" "$1" "$inputs" "$work/snapshot" "${2:-$work/results}" > "$work/stdout" 2> "$work/stderr" || rc=$?
}
refuse() {
    invoke "$1"
    [ "$rc" -eq 4 ]
    [ ! -e "$work/results" ]
    grep -Fq "$2" "$work/stderr"
}
control() {
    out=${1:-$work/results}
    invoke "$src" "$out"
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$out/build.log"
    rm -rf -- "$out"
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
# Output must stay outside the checkout, including after physical path resolution.
ln -s "$src" "$work/source-alias"
for destination in "$src" "$src/new-results" "$work/source-alias/new-results"; do
    invoke "$src" "$destination"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results must be outside the source checkout' "$work/stderr"
    [ ! -e "$src/new-results" ]
    [ -z "$(git -C "$src" status --porcelain=v1 --untracked-files=all --ignored)" ]
done
# A preexisting output directory must not be reused or overwritten.
mkdir "$work/existing"
printf 'prior result\n' > "$work/existing/build.log"
invoke "$src" "$work/existing"
[ "$rc" -ne 0 ]
[ "$(cat "$work/existing/build.log")" = 'prior result' ]
[ ! -e "$work/existing/serial.log" ]
# A sibling sharing the checkout name prefix is not a descendant.
control "$work/source-results"
control
printf 'PASS: eight source refusals, four output refusals, seven clean preflight controls\n'
