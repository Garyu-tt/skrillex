#!/bin/sh
# Synthetic preflight only: no guest execution or private checkpoint needed.
set -eu
require_absent() {
    if [ -e "$1" ] || [ -L "$1" ]; then
        printf 'Unexpected filesystem entry: %s\n' "$1" >&2
        exit 1
    fi
}
require_manifest_file() {
    if [ ! -f "$1" ] || [ -L "$1" ]; then
        printf 'Expected a regular manifest: %s\n' "$1" >&2
        exit 1
    fi
}
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
src=$work/source
inputs=$work/inputs
mkdir -p "$src/evidence" "$inputs"
printf 'fixture\n' > "$inputs/bzImage"
printf 'initramfs\n' > "$inputs/initramfs.gz"
printf 'snapshot\n' > "$work/snapshot"
(cd "$inputs"; sha256sum bzImage initramfs.gz) > "$src/evidence/INPUT-SHA256SUMS"
sha256sum "$work/snapshot" > "$src/evidence/CHECKPOINT-SHA256SUMS"
printf 'ignored.o\n' > "$src/.gitignore"
printf 'original\n' > "$src/tracked"
printf 'ifneq ($(origin CC),default)\n$(error inherited CC selection)\nendif\nifneq ($(origin CFLAGS),command line)\n$(error CFLAGS not pinned by command line)\nendif\nifneq ($(findstring SYNTHETIC_BAD_CFLAGS,$(CFLAGS)),)\n$(error inherited CFLAGS)\nendif\nifneq ($(origin BUILD_DIR),command line)\n$(error BUILD_DIR not pinned by command line)\nendif\nifeq ($(filter .witness-build.%%,$(BUILD_DIR)),)\n$(error nonprivate BUILD_DIR)\nendif\nifneq ($(MAKELEVEL),0)\n$(error inherited recursive make state)\nendif\nifneq ($(findstring SYNTHETIC_OVERRIDE,$(MAKEOVERRIDES)),)\n$(error inherited MAKEOVERRIDES)\nendif\nifneq ($(strip $(CPPFLAGS) $(LDFLAGS) $(CPATH) $(C_INCLUDE_PATH) $(GCC_EXEC_PREFIX) $(COMPILER_PATH) $(LIBRARY_PATH) $(GCC_COMPARE_DEBUG) $(LD_RUN_PATH) $(GNUTARGET) $(DEPENDENCIES_OUTPUT) $(SUNPRO_DEPENDENCIES)),)\n$(error inherited compiler or linker flags)\nendif\n$(BUILD_DIR)/linux-replay:\n\t@echo PREFLIGHT_REACHED_MAKE\n\t@false\n' > "$src/Makefile"
ln -s tracked "$src/link"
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
    cp "$src/.git/index" "$work/refuse-index-before"
    invoke "$1"
    [ "$rc" -eq 4 ]
    require_absent "$work/results"
    grep -Fq "$2" "$work/stderr"
    cmp "$src/.git/index" "$work/refuse-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
}
control() {
    cp "$src/.git/index" "$work/control-index-before"
    invoke "$src" "${1:-$work/snapshot}"
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/serial.log"
    require_absent "$work/results/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/control-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -rf -- "$work/results"
}
control
# An empty results path must be a classified usage refusal, before any build.
cp "$src/.git/index" "$work/empty-results-index-before"
rc=0
sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" '' > "$work/stdout" 2> "$work/stderr" || rc=$?
[ "$rc" -eq 2 ]
grep -Fxq 'Results path could not be resolved' "$work/stderr"
require_absent "$work/results"
cmp "$src/.git/index" "$work/empty-results-index-before"
[ "$(cat "$src/tracked")" = original ]
for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
control
cmp "$src/.git/index" "$work/empty-results-index-before"
printf 'PASS: empty results path refusal and clean retry\n'
# A corrupt index must be a classified source refusal, not a raw Git exit.
cp "$src/.git/index" "$work/valid-index"
for corruption in truncated signature; do
    case "$corruption" in
        truncated) printf DIRC > "$src/.git/index";;
        signature) printf 'not an index' > "$src/.git/index";;
    esac
    cp "$src/.git/index" "$work/corrupt-index"
    refuse "$src" 'Source index could not be read'
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/corrupt-index"
    [ "$(cat "$src/tracked")" = original ]
    cp "$work/valid-index" "$src/.git/index"
    control
    cmp "$src/.git/index" "$work/valid-index"
done
printf 'PASS: corrupt index refusals preserve bytes and permit clean retries\n'
# A corrupt packed-refs file must be a classified source refusal.
# Keep a genuinely stale index through the early ref failure and the repaired retry.
touch -t 200101010000 "$src/tracked"
git -C "$src" update-index --refresh
touch -t 200001010000 "$src/tracked"
printf 'broken\n' > "$src/.git/packed-refs"
cp "$src/.git/packed-refs" "$work/packed-refs-before"
cp "$src/.git/index" "$work/packed-index-before"
refuse "$src" 'Source replacement refs could not be read'
require_absent "$work/results"
cmp "$src/.git/packed-refs" "$work/packed-refs-before"
cmp "$src/.git/index" "$work/packed-index-before"
[ "$(cat "$src/tracked")" = original ]
rm -- "$src/.git/packed-refs"
cp "$work/packed-index-before" "$work/packed-index-refresh-control"
GIT_INDEX_FILE="$work/packed-index-refresh-control" git -C "$src" update-index --refresh
if cmp -s "$work/packed-index-before" "$work/packed-index-refresh-control"; then
    echo 'Packed refs fixture failed to create stale index metadata' >&2
    exit 1
fi
cmp "$src/.git/index" "$work/packed-index-before"
control
cmp "$src/.git/index" "$work/packed-index-before"
printf 'PASS: unreadable replacement refs refusal and clean retry\n'
# Invalid diff-only configuration must be distinguished from changed bytes.
for key in diff.algorithm diff.mnemonicPrefix diff.renames; do
    touch -t 200101010000 "$src/tracked"
    git -C "$src" update-index --refresh
    touch -t 200001010000 "$src/tracked"
    git -C "$src" config "$key" invalid
    cp "$src/.git/config" "$work/diff-config-before"
    cp "$src/.git/index" "$work/diff-index-before"
    refuse "$src" 'Source diff could not be read'
    cmp "$src/.git/config" "$work/diff-config-before"
    cmp "$src/.git/index" "$work/diff-index-before"
    [ "$(cat "$src/tracked")" = original ]
    git -C "$src" config --unset "$key"
    cp "$work/diff-index-before" "$work/diff-index-refresh-control"
    GIT_INDEX_FILE="$work/diff-index-refresh-control" git -C "$src" update-index --refresh
    if cmp -s "$work/diff-index-before" "$work/diff-index-refresh-control"; then
        echo 'Invalid diff config fixture failed to create stale index metadata' >&2
        exit 1
    fi
    cmp "$src/.git/index" "$work/diff-index-before"
    control
    cmp "$src/.git/index" "$work/diff-index-before"
done
printf 'PASS: unreadable Git diff refusals and clean retries\n'
# Invalid status-only configuration must refuse without changing caller files.
for key in status.relativePaths status.showUntrackedFiles; do
    touch -t 200101010000 "$src/tracked"
    git -C "$src" update-index --refresh
    touch -t 200001010000 "$src/tracked"
    git -C "$src" config "$key" invalid
    cp "$src/.git/config" "$work/status-config-before"
    cp "$src/.git/index" "$work/status-index-before"
    refuse "$src" 'Source status could not be read'
    require_absent "$work/results"
    cmp "$src/.git/config" "$work/status-config-before"
    cmp "$src/.git/index" "$work/status-index-before"
    [ "$(cat "$src/tracked")" = original ]
    git -C "$src" config --unset "$key"
    cp "$work/status-index-before" "$work/status-index-refresh-control"
    GIT_INDEX_FILE="$work/status-index-refresh-control" git -C "$src" update-index --refresh
    if cmp -s "$work/status-index-before" "$work/status-index-refresh-control"; then
        echo 'Invalid status config fixture failed to create stale index metadata' >&2
        exit 1
    fi
    cmp "$src/.git/index" "$work/status-index-before"
    control
    cmp "$src/.git/index" "$work/status-index-before"
done
printf 'PASS: unreadable Git status refusals and clean retries\n'
# Even unchanged bytes with stale stat metadata must not cause Git to
# rewrite the caller's index during successful or refused preflight.
for kind in clean untracked ignored.o; do
    touch -t 200101010000 "$src/tracked"
    git -C "$src" update-index --refresh
    touch -t 200001010000 "$src/tracked"
    cp "$src/.git/index" "$work/stat-index-before"
    cp "$work/stat-index-before" "$work/stat-index-refresh-control"
    GIT_INDEX_FILE="$work/stat-index-refresh-control" git -C "$src" update-index --refresh
    if cmp -s "$work/stat-index-before" "$work/stat-index-refresh-control"; then
        echo 'Source preflight fixture failed to create stale index metadata' >&2
        exit 1
    fi
    cmp "$src/.git/index" "$work/stat-index-before"
    if [ "$kind" = clean ]; then
        control
    else
        printf 'preserve\n' > "$src/$kind"
        refuse "$src" 'Source checkout must be fresh (including ignored files)'
        [ "$(cat "$src/$kind")" = preserve ]
        rm -- "$src/$kind"
    fi
    cmp "$src/.git/index" "$work/stat-index-before"
    [ "$(cat "$src/tracked")" = original ]
    control
    cmp "$src/.git/index" "$work/stat-index-before"
done
printf 'PASS: index stat cache preserved on clean and refused preflight and retries\n'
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
printf 'PASS: eight refusals, five clean preflight controls\n'

# Preserve the checkpoint filename regression in hosted synthetic preflight.
for checkpoint in "$work/snapshot\backslash" "$work/snapshot
newline"; do
    cp -- "$work/snapshot" "$checkpoint"
    control "$checkpoint"
    cmp "$work/snapshot" "$checkpoint"
done
printf 'wrong\n' > "$work/wrong-snapshot"
mkdir "$work/checkpoint-directory"
for checkpoint in "$work/wrong-snapshot" "$work/checkpoint-directory"; do
    invoke "$src" "$checkpoint"
    [ "$rc" -eq 3 ]
    [ ! -e "$work/results/build.log" ]
    if [ -d "$checkpoint" ]; then
        grep -Fq 'Checkpoint must be a regular file' "$work/stderr"
    else
        grep -Fq 'Checkpoint digest mismatch' "$work/stderr"
        [ "$(cat "$checkpoint")" = wrong ]
    fi
    rm -rf -- "$work/results"
    control
done
printf 'PASS: two literal checkpoint names, two checkpoint refusals, two recovery controls\n'

# The realpath line terminator must not strip newline bytes from the filename.
for checkpoint in "$work/decoy
" "$work/decoy

"; do
    printf 'wrong\n' > "$work/decoy"
    cp -- "$work/snapshot" "$checkpoint"
    control "$checkpoint"
    cmp "$work/snapshot" "$checkpoint"
    cp -- "$work/snapshot" "$work/decoy"
    printf 'wrong\n' > "$checkpoint"
    invoke "$src" "$checkpoint"
    [ "$rc" -eq 3 ]
    [ ! -e "$work/results/build.log" ]
    grep -Fq 'Checkpoint digest mismatch' "$work/stderr"
    [ "$(cat "$checkpoint")" = wrong ]
    cmp "$work/snapshot" "$work/decoy"
    rm -rf -- "$work/results"
    control
done
printf 'PASS: trailing newline checkpoint identity and recovery\n'

# Results paths must keep literal trailing newlines, not select a sibling.
for result_dir in "$work/output
" "$work/output

"; do
    mkdir "$work/output"
    printf 'keep\n' > "$work/output/sentinel"
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$result_dir" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$result_dir/build.log"
    [ "$(cat "$work/output/sentinel")" = keep ]
    [ ! -e "$work/output/build.log" ]
    rm -rf -- "$result_dir" "$work/output"
    control
done
printf 'PASS: trailing newline results path identity and recovery\n'

# Keep wrong sibling paths present so silently stripped newlines cannot pass.
for suffix in '
' '

'; do
    for kind in source inputs both; do
        literal_src=$src
        literal_inputs=$inputs
        case "$kind" in source|both)
            literal_src=$src$suffix
            mv -- "$src" "$literal_src"
            mkdir "$src"
            printf 'keep\n' > "$src/sentinel";;
        esac
        case "$kind" in inputs|both)
            literal_inputs=$inputs$suffix
            mv -- "$inputs" "$literal_inputs"
            mkdir "$inputs"
            printf 'wrong\n' > "$inputs/bzImage";;
        esac
        rc=0
        sh "$work/reproduce.sh" "$literal_src" "$literal_inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -ne 0 ]
        grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
        rm -rf -- "$work/results"
        case "$kind" in source|both)
            [ "$(cat "$src/sentinel")" = keep ]
            rm -rf -- "$src"
            mv -- "$literal_src" "$src";;
        esac
        case "$kind" in inputs|both)
            [ "$(cat "$inputs/bzImage")" = wrong ]
            rm -rf -- "$inputs"
            mv -- "$literal_inputs" "$inputs";;
        esac
        control
    done
done
printf 'PASS: six literal source/input path combinations and six recovery controls\n'

# An alternate clean index must not hide flags in the actual source index.
cp "$src/.git/index" "$work/alternate-index"
git -C "$src" update-index --assume-unchanged tracked
rc=0
env GIT_INDEX_FILE="$work/alternate-index" sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
[ "$rc" -eq 4 ]
[ ! -e "$work/results" ]
grep -Fq 'Source verification requires an unset Git override: GIT_INDEX_FILE' "$work/stderr"
[ "$(git -C "$src" ls-files -v -- tracked)" = 'h tracked' ]
git -C "$src" update-index --no-assume-unchanged tracked
# A failed Git override-list query must be a classified source refusal.
mkdir "$work/git-discovery-failure"
cat > "$work/git-discovery-failure/git" <<'GIT'
#!/bin/sh
printf '%s\n' "$*" >> "$WITNESS_GIT_CALLS"
exit 17
GIT
chmod +x "$work/git-discovery-failure/git"
cp "$src/.git/index" "$work/discovery-index-before"
: > "$work/discovery-calls"
rc=0
PATH="$work/git-discovery-failure:$PATH" WITNESS_GIT_CALLS="$work/discovery-calls" sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
[ "$rc" -eq 4 ]
grep -Fxq 'Source Git override list could not be read' "$work/stderr"
[ "$(cat "$work/discovery-calls")" = 'rev-parse --local-env-vars' ]
require_absent "$work/results"
cmp "$src/.git/index" "$work/discovery-index-before"
[ "$(cat "$src/tracked")" = original ]
for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
control
cmp "$src/.git/index" "$work/discovery-index-before"
printf 'PASS: Git override discovery failure and clean retry\n'
# Keep a fixed minimum contract as well as exercising the installed Git's list.
local_git_vars=$(git rev-parse --local-env-vars)
for required in GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_CONFIG_COUNT; do
    printf '%s\n' "$local_git_vars" | grep -Fxq "$required"
done
for name in $local_git_vars; do
    for value in '' "$work/override"; do
        cp "$src/.git/index" "$work/override-index-before"
        rc=0
        env "$name=$value" sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -eq 4 ]
        require_absent "$work/results"
        grep -Fxq "Source verification requires an unset Git override: $name" "$work/stderr"
        cmp "$src/.git/index" "$work/override-index-before"
        [ "$(cat "$src/tracked")" = original ]
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        control
        cmp "$src/.git/index" "$work/override-index-before"
    done
done
printf 'PASS: all listed Git override refusals (empty and nonempty) and clean retries\n'

# A local replacement commit can present modified bytes as a clean pinned checkout.
control
printf 'replacement\n' > "$src/tracked"
git -C "$src" add tracked
tree=$(git -C "$src" write-tree)
replacement=$(printf 'replacement\n' | git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit-tree "$tree" -p "$pin")
git -C "$src" replace "$pin" "$replacement"
[ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
[ -z "$(git -C "$src" status --porcelain)" ]
refuse "$src" 'Source checkout must not contain Git replacement refs'
[ "$(cat "$src/tracked")" = replacement ]
git -C "$src" replace -d "$pin"
git -C "$src" reset --hard "$pin" >/dev/null
control
printf 'PASS: Git replacement refusal and two clean controls\n'
# Replacement refs are forbidden even when the replacement has exactly the
# pinned tree. Preserve a stale caller index across refusal and repair.
touch -t 200101010000 "$src/tracked"
git -C "$src" update-index --refresh
touch -t 200001010000 "$src/tracked"
same_tree=$(git -C "$src" rev-parse "$pin^{tree}")
same_replacement=$(printf 'same tree replacement\n' | git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit-tree "$same_tree" -p "$pin")
git -C "$src" replace "$pin" "$same_replacement"
cp "$src/.git/index" "$work/same-replace-index-before"
refuse "$src" 'Source checkout must not contain Git replacement refs'
[ "$(git -C "$src" rev-parse "refs/replace/$pin")" = "$same_replacement" ]
[ "$(cat "$src/tracked")" = original ]
git -C "$src" replace -d "$pin"
cp "$work/same-replace-index-before" "$work/same-replace-refresh-control"
GIT_INDEX_FILE="$work/same-replace-refresh-control" git -C "$src" update-index --refresh
if cmp -s "$work/same-replace-index-before" "$work/same-replace-refresh-control"; then
    echo 'Same-tree replacement fixture failed to create stale index metadata' >&2
    exit 1
fi
cmp "$src/.git/index" "$work/same-replace-index-before"
control
cmp "$src/.git/index" "$work/same-replace-index-before"
printf 'PASS: same-tree replacement refusal and stale-index recovery\n'
# Packed replacement refs must be rejected just like loose refs. Keep the
# packed ref bytes and stale caller index intact, then retry after repair.
touch -t 200101010000 "$src/tracked"
git -C "$src" update-index --refresh
touch -t 200001010000 "$src/tracked"
git -C "$src" replace "$pin" "$same_replacement"
git -C "$src" pack-refs --all
require_absent "$src/.git/refs/replace/$pin"
grep -Fxq "$same_replacement refs/replace/$pin" "$src/.git/packed-refs"
cp "$src/.git/packed-refs" "$work/packed-replace-before"
cp "$src/.git/index" "$work/packed-replace-index-before"
refuse "$src" 'Source checkout must not contain Git replacement refs'
cmp "$src/.git/packed-refs" "$work/packed-replace-before"
[ "$(cat "$src/tracked")" = original ]
git -C "$src" replace -d "$pin"
cp "$work/packed-replace-index-before" "$work/packed-replace-refresh-control"
GIT_INDEX_FILE="$work/packed-replace-refresh-control" git -C "$src" update-index --refresh
if cmp -s "$work/packed-replace-index-before" "$work/packed-replace-refresh-control"; then
    echo 'Packed replacement fixture failed to create stale index metadata' >&2
    exit 1
fi
cmp "$src/.git/index" "$work/packed-replace-index-before"
control
cmp "$src/.git/index" "$work/packed-replace-index-before"
printf 'PASS: packed replacement refusal and stale-index recovery\n'
# Reject a packed replacement of an unrelated commit, not only HEAD.
# Neither the pinned tree nor the current checkout is affected by this ref.
unrelated=$(printf 'unrelated commit\n' | git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit-tree "$same_tree")
[ "$unrelated" != "$pin" ]
git -C "$src" replace "$unrelated" "$same_replacement"
git -C "$src" pack-refs --all
require_absent "$src/.git/refs/replace/$unrelated"
grep -Fxq "$same_replacement refs/replace/$unrelated" "$src/.git/packed-refs"
[ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
[ "$(git -C "$src" rev-parse 'HEAD^{tree}')" = "$same_tree" ]
cp "$src/.git/packed-refs" "$work/unrelated-packed-before"
cp "$src/.git/index" "$work/unrelated-index-before"
refuse "$src" 'Source checkout must not contain Git replacement refs'
cmp "$src/.git/packed-refs" "$work/unrelated-packed-before"
cmp "$src/.git/index" "$work/unrelated-index-before"
git -C "$src" replace -d "$unrelated"
control
cmp "$src/.git/index" "$work/unrelated-index-before"
printf 'PASS: unrelated packed replacement refusal and clean retry\n'

# A local core.filemode=false must not hide a changed executable bit.
control
git -C "$src" config core.filemode false
chmod +x "$src/tracked"
[ -z "$(git -C "$src" status --porcelain)" ]
refuse "$src" 'Source digest mismatch'
[ -x "$src/tracked" ]
[ "$(cat "$src/tracked")" = original ]
[ "$(git -C "$src" config core.filemode)" = false ]
chmod -x "$src/tracked"
control
git -C "$src" config core.filemode true
control
printf 'PASS: executable mode refusal and three clean controls\n'

# core.symlinks=false must not disguise a replaced tracked symlink.
control
git -C "$src" config core.symlinks false
control
rm -- "$src/link"
printf tracked > "$src/link"
[ -z "$(git -C "$src" status --porcelain)" ]
refuse "$src" 'Source digest mismatch'
[ ! -L "$src/link" ]
[ "$(cat "$src/link")" = tracked ]
[ "$(git -C "$src" config core.symlinks)" = false ]
rm -- "$src/link"
ln -s tracked "$src/link"
control
git -C "$src" config core.symlinks true
control
printf 'PASS: tracked symlink type refusal and four clean controls\n'

# A stale filesystem-monitor hook can hide changed tracked bytes from Git.
control
hook=$work/fsmonitor-fixture
cat > "$hook" <<'HOOK'
#!/bin/sh
: > "$0.marker"
printf 'token\0'
HOOK
chmod +x "$hook"
git -C "$src" config core.fsmonitor "$hook"
git -C "$src" config core.fsmonitorHookVersion 2
# Prime the monitor cache, then change a tracked file without reporting its path.
[ -z "$(git -C "$src" status --porcelain)" ]
[ -z "$(git -C "$src" status --porcelain)" ]
printf 'changed bytes\n' > "$src/tracked"
[ "$(git -C "$src" ls-files -v -- tracked)" = 'H tracked' ]
[ -z "$(git -C "$src" status --porcelain)" ]
[ -f "$hook.marker" ]
rm -- "$hook.marker"
refuse "$src" 'Source digest mismatch'
[ ! -e "$hook.marker" ]
[ "$(cat "$src/tracked")" = 'changed bytes' ]
[ "$(git -C "$src" config core.fsmonitor)" = "$hook" ]
printf 'original\n' > "$src/tracked"
control
[ ! -e "$hook.marker" ]
git -C "$src" config --unset core.fsmonitor
git -C "$src" config --unset core.fsmonitorHookVersion
control
printf 'PASS: stale filesystem monitor refusal, no hook execution and three clean controls\n'

# A weakened stat cache can hide a same-size edit with a restored mtime.
control
# Prime the synthetic index explicitly; production preflight is read-only.
git -C "$src" update-index --refresh
git -C "$src" config core.trustctime false
git -C "$src" config core.checkStat minimal
cp -p "$src/tracked" "$work/tracked-stamp"
# Ensure the index timestamp is strictly newer than the tracked file's mtime.
sleep 1
touch "$src/.git/index"
sleep 1
printf 'modified\n' > "$src/tracked"
touch -r "$work/tracked-stamp" "$src/tracked"
[ "$(git -C "$src" ls-files -v -- tracked)" = 'H tracked' ]
[ -z "$(git -C "$src" status --porcelain)" ]
refuse "$src" 'Source digest mismatch'
[ "$(cat "$src/tracked")" = modified ]
[ "$(git -C "$src" config core.trustctime)" = false ]
[ "$(git -C "$src" config core.checkStat)" = minimal ]
printf 'original\n' > "$src/tracked"
control
git -C "$src" config --unset core.trustctime
git -C "$src" config --unset core.checkStat
control
printf 'PASS: weakened stat-cache refusal and three clean controls\n'

# Compose stat-cache and monitor defenses; neither may mask the other.
control
# Establish the fixture cache before enabling the deliberately weak settings.
git -C "$src" update-index --refresh
hook=$work/combined-monitor
cat > "$hook" <<'HOOK'
#!/bin/sh
: > "$0.marker"
printf 'token\0'
HOOK
chmod +x "$hook"
git -C "$src" config core.fsmonitor "$hook"
git -C "$src" config core.fsmonitorHookVersion 2
git -C "$src" config core.trustctime false
git -C "$src" config core.checkStat minimal
cp -p "$src/tracked" "$work/combined-stamp"
sleep 1
[ -z "$(git -C "$src" status --porcelain)" ]
[ -z "$(git -C "$src" status --porcelain)" ]
touch "$src/.git/index"
sleep 1
printf 'modified\n' > "$src/tracked"
touch -r "$work/combined-stamp" "$src/tracked"
[ -z "$(git -C "$src" status --porcelain)" ]
[ -f "$hook.marker" ]
rm -- "$hook.marker"
refuse "$src" 'Source digest mismatch'
[ ! -e "$hook.marker" ]
[ "$(cat "$src/tracked")" = modified ]
printf 'original\n' > "$src/tracked"
control
for name in untracked ignored.o; do
    printf 'keep\n' > "$src/$name"
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ "$(cat "$src/$name")" = keep ]
    [ ! -e "$hook.marker" ]
    rm -- "$src/$name"
    control
done
[ ! -e "$hook.marker" ]
[ "$(git -C "$src" config core.fsmonitor)" = "$hook" ]
[ "$(git -C "$src" config core.trustctime)" = false ]
[ "$(git -C "$src" config core.checkStat)" = minimal ]
for key in core.fsmonitor core.fsmonitorHookVersion core.trustctime core.checkStat; do
    git -C "$src" config --unset "$key"
done
control
printf 'PASS: combined cache refusal, untracked/ignored refusal and five clean controls\n'

# A case-folding configuration can hide a distinct untracked file on Linux.
control
git -C "$src" config core.ignoreCase true
for name in TRACKED Tracked; do
    printf 'distinct\n' > "$src/$name"
    [ "$(cat "$src/tracked")" = original ]
    [ -z "$(git -C "$src" status --porcelain=v1 --untracked-files=all --ignored)" ]
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ "$(cat "$src/$name")" = distinct ]
    [ "$(cat "$src/tracked")" = original ]
    [ "$(git -C "$src" config core.ignoreCase)" = true ]
    rm -- "$src/$name"
    control
done
git -C "$src" config --unset core.ignoreCase
control
printf 'PASS: two case-collision refusals and four clean controls\n'

# Observe transient allocation even if the private build is cleaned up later.
reservation_real_mktemp=$(command -v mktemp)
mkdir "$work/reservation-bin"
cat > "$work/reservation-bin/mktemp" <<'SH'
#!/bin/sh
if [ "$#" -eq 2 ] && [ "$1" = -d ] && [ "$2" = "$WITNESS_BUILD_TEMPLATE" ]; then
    printf 'allocation\n' >> "$WITNESS_RESERVATION_MARKER"
    if [ -n "${STAGED_PREFLIGHT_TRACE:-}" ]; then printf 'allocate\n' >> "$STAGED_PREFLIGHT_TRACE"; fi
    case "${STAGED_ALLOCATION_FAIL:-no}" in
        shaped-alias|shaped-dangling) ln -s -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-file) cp -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-extra-lf|shaped-missing-lf) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            if [ "$STAGED_ALLOCATION_FAIL" = shaped-extra-lf ]; then printf '%s\n\n' "$STAGED_ALLOCATION_OUTPUT"; else printf '%s' "$STAGED_ALLOCATION_OUTPUT"; fi
            exit 0 ;;
        shaped-find-failure) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-dotfile) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            cp -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/.sentinel" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-child-hardlink) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            ln -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/child" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-child-fifo) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            mkfifo -- "$STAGED_ALLOCATION_OUTPUT/child" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-child-directory) mkdir -p -- "$STAGED_ALLOCATION_OUTPUT/child" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-child-dangling) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            ln -s -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/child" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-newline) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            name=$(printf '\n.'); name=${name%.}
            cp -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/$name" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-nonempty) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            cp -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/hidden" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-fifo) mkfifo -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        shaped-punctuation) mkdir -- "$STAGED_ALLOCATION_OUTPUT" || exit 98
            cp -- "$STAGED_ALLOCATION_PAYLOAD" "$STAGED_ALLOCATION_OUTPUT/sentinel" || exit 98
            printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        false-success|shaped-missing) printf '%s\n' "$STAGED_ALLOCATION_OUTPUT"; exit 0 ;;
        partial) printf '%s\n' "$STAGED_ALLOCATION_OUTPUT" ;;
        yes) ;;
        *) exec "$WITNESS_REAL_MKTEMP" "$@" ;;
    esac
    echo STAGED_ALLOCATION_FAILURE >&2
    exit 9
fi
exec "$WITNESS_REAL_MKTEMP" "$@"
SH
chmod +x "$work/reservation-bin/mktemp"
reservation_real_find=$(command -v find)
cat > "$work/reservation-bin/find" <<'SH'
#!/bin/sh
if [ "${STAGED_ALLOCATION_FAIL:-}" = shaped-find-failure ] && [ "$1" = "$STAGED_ALLOCATION_OUTPUT" ]; then
    exit 9
fi
exec "$WITNESS_REAL_FIND" "$@"
SH
chmod +x "$work/reservation-bin/find"
# Observe the results leaf reservation separately from the private build.
reservation_real_mkdir=$(command -v mkdir)
cat > "$work/reservation-bin/mkdir" <<'SH'
#!/bin/sh
if [ -n "${STAGED_PREFLIGHT_TRACE:-}" ] && [ "$#" -eq 2 ] && [ "$1" = -- ] && [ "$2" = "$WITNESS_RESULTS_LEAF" ]; then
    printf 'reserve\n' >> "$STAGED_PREFLIGHT_TRACE"
fi
exec "$WITNESS_REAL_MKDIR" "$@"
SH
chmod +x "$work/reservation-bin/mkdir"
reservation_marker=$work/reservation-allocation
reservation_invoke() {
    rm -f -- "$reservation_marker"
    rc=0
    PATH="$work/reservation-bin:$PATH" WITNESS_BUILD_TEMPLATE="$src/.witness-build.XXXXXXXX" WITNESS_RESERVATION_MARKER="$reservation_marker" WITNESS_REAL_MKTEMP="$reservation_real_mktemp" WITNESS_REAL_FIND="$reservation_real_find" WITNESS_REAL_MKDIR="$reservation_real_mkdir" WITNESS_RESULTS_LEAF="$1" timeout 30 sh "$work/reproduce.sh" "$src" "$inputs" "${2:-$work/snapshot}" "$1" > "$work/stdout" 2> "$work/stderr" || rc=$?
}
# Reject direct and symlinked results inside the pinned source without touching it.
ln -s "$src" "$work/source-alias"
ln -s "$src/forbidden-output" "$work/dangling-output"
for result_dir in "$src" "$src/forbidden-output" "$work/source-alias/forbidden-output" "$work/dangling-output"; do
    cp "$src/.git/index" "$work/source-results-index-before"
    reservation_invoke "$result_dir"
    require_absent "$reservation_marker"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results must be outside the source checkout' "$work/stderr"
    cmp "$src/.git/index" "$work/source-results-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    [ ! -e "$src/forbidden-output" ]
    [ ! -e "$src/build.log" ]
    [ -z "$(git --no-optional-locks -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    [ "$(cat "$src/tracked")" = original ]
    # A fresh sibling with the same path prefix is allowed.
    cp "$src/.git/index" "$work/source-results-control-index-before"
    reservation_invoke "$src-results"
    [ "$(cat "$reservation_marker")" = allocation ]
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$src-results/build.log"
    require_absent "$src-results/replay.log"
    require_absent "$src-results/serial.log"
    require_absent "$src-results/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/source-results-control-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    [ -z "$(git --no-optional-locks -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    [ "$(cat "$src/tracked")" = original ]
    rm -rf -- "$src-results"
done
[ -L "$work/source-alias" ]
[ -L "$work/dangling-output" ]
# Never reuse or overwrite an existing results directory, including via an alias.
mkdir "$work/existing-results"
printf 'keep\n' > "$work/existing-results/build.log"
ln -s "$work/existing-results" "$work/existing-alias"
for result_dir in "$work/existing-results" "$work/existing-alias"; do
    cp "$src/.git/index" "$work/reservation-index-before"
    rc=0
    reservation_invoke "$result_dir"
    require_absent "$reservation_marker"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results directory could not be reserved' "$work/stderr"
    cmp "$src/.git/index" "$work/reservation-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    [ "$(cat "$work/existing-results/build.log")" = keep ]
    require_absent "$work/existing-results/serial.log"
    require_absent "$work/existing-results/replay.log"
    require_absent "$work/existing-results/RESULT-SHA256SUMS"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/fresh-results" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/fresh-results/build.log"
    rm -rf -- "$work/fresh-results"
done
printf 'PASS: six unsafe results refusals and six fresh recovery controls\n'

# An existing dangling results leaf must not be converted into a fresh target.
# Parent-directory aliases with a genuinely absent leaf remain supported.
for suffix in '' / /.; do
    target=$work/fresh-external-target
    alias=$work/dangling-external-results
    ln -s "$target" "$alias"
    rc=0
    cp "$src/.git/index" "$work/reservation-matrix-index-before"
    reservation_invoke "$alias$suffix"
    require_absent "$reservation_marker"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results directory could not be reserved' "$work/stderr"
    cmp "$src/.git/index" "$work/reservation-matrix-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    [ -L "$alias" ]
    [ "$(readlink "$alias")" = "$target" ]
    require_absent "$target"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    rm -- "$alias"
    # Repair the leaf path and prove the build is reached.
    rc=0
    reservation_invoke "$alias"
    [ "$(cat "$reservation_marker")" = allocation ]
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$alias/build.log"
    rm -rf -- "$alias"
done
mkdir "$work/real-results-parent"
ln -s "$work/real-results-parent" "$work/results-parent-alias"
rc=0
sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results-parent-alias/fresh" > "$work/stdout" 2> "$work/stderr" || rc=$?
[ "$rc" -ne 0 ]
grep -Fxq PREFLIGHT_REACHED_MAKE "$work/real-results-parent/fresh/build.log"
[ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
printf 'PASS: three dangling result leaf refusals, three repaired paths and one parent alias control\n'


# Resolve parent traversal physically after following a directory symlink.
ln -s "$src/evidence" "$work/results-alias-into-source"
mkdir -p "$work/results-outside/nested"
ln -s "$work/results-outside/nested" "$work/results-alias-outside"
for leaf in fresh 'fresh with space'; do
    rc=0
    reservation_invoke "$work/results-alias-into-source/../$leaf"
    require_absent "$reservation_marker"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results must be outside the source checkout' "$work/stderr"
    require_absent "$src/$leaf"
    require_absent "$work/$leaf"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results-alias-outside/../$leaf" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -ne 0 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results-outside/$leaf/build.log"
    require_absent "$work/$leaf"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
done
printf 'PASS: physical parent traversal refuses source and allows external results\n'


# Canonicalization must not bypass a missing or non-directory path component.
printf 'keep\n' > "$work/not-directory"
ln -s "$work/missing-target" "$work/dangling-parent"
ln -s "$work/not-directory" "$work/file-parent-alias"
for parent in missing-parent not-directory dangling-parent file-parent-alias; do
    for leaf in unused-result 'unused result'; do
        rc=0
        cp "$src/.git/index" "$work/reservation-matrix-index-before"
        reservation_invoke "$work/$parent/../$leaf"
        require_absent "$reservation_marker"
        [ "$rc" -eq 2 ]
        grep -Fxq 'Results directory could not be reserved' "$work/stderr"
        cmp "$src/.git/index" "$work/reservation-matrix-index-before"
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        require_absent "$work/$leaf"
        require_absent "$work/missing-parent"
        require_absent "$work/missing-target"
        [ "$(cat "$work/not-directory")" = keep ]
        [ "$(readlink "$work/dangling-parent")" = "$work/missing-target" ]
        [ "$(readlink "$work/file-parent-alias")" = "$work/not-directory" ]
        [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
        rc=0
        sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/$leaf" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -ne 0 ]
        grep -Fxq PREFLIGHT_REACHED_MAKE "$work/$leaf/build.log"
        rm -rf -- "$work/$leaf"
    done
done
printf 'PASS: eight invalid parent traversal refusals and eight direct recovery controls\n'


# Existing non-directory result leaves must survive refusal, including aliases.
# Observe allocation separately: a failed log redirection could otherwise hide
# an ignored mkdir failure followed by a build-directory allocation and cleanup.
occupied_real_mktemp=$(command -v mktemp)
mkdir "$work/occupied-bin"
cat > "$work/occupied-bin/mktemp" <<'EOF'
#!/bin/sh
printf 'allocation\n' >> "$WITNESS_MKTEMP_MARKER"
exec "$WITNESS_REAL_MKTEMP" "$@"
EOF
chmod +x "$work/occupied-bin/mktemp"
occupied_marker=$work/occupied-allocation
for kind in file fifo; do
    target=$work/occupied-result
    alias=$work/occupied-result-alias
    case "$kind" in
        file) printf 'keep\n' > "$target";;
        fifo) mkfifo "$target";;
    esac
    ln -s "$target" "$alias"
    for leaf in "$target" "$alias"; do
        for suffix in '' / /.; do
            rm -f -- "$occupied_marker"
            rc=0
            cp "$src/.git/index" "$work/reservation-matrix-index-before"
            PATH="$work/occupied-bin:$PATH" WITNESS_MKTEMP_MARKER="$occupied_marker" WITNESS_REAL_MKTEMP="$occupied_real_mktemp" timeout 30 sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$leaf$suffix" > "$work/stdout" 2> "$work/stderr" || rc=$?
            [ "$rc" -eq 2 ]
            grep -Fxq 'Results directory could not be reserved' "$work/stderr"
            cmp "$src/.git/index" "$work/reservation-matrix-index-before"
            for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
            require_absent "$occupied_marker"
            [ -L "$alias" ]
            [ "$(readlink "$alias")" = "$target" ]
            case "$kind" in
                file) [ -f "$target" ] && [ ! -L "$target" ] && [ "$(cat "$target")" = keep ] || exit 1;;
                fifo) [ -p "$target" ] && [ ! -L "$target" ] || exit 1;;
            esac
            [ -z "$(git --no-optional-locks -C "$src" status --porcelain --untracked-files=all --ignored)" ]
        done
    done
    rm -- "$alias" "$target"
    for leaf in "$target" "$alias"; do
        rm -f -- "$occupied_marker"
        rc=0
        PATH="$work/occupied-bin:$PATH" WITNESS_MKTEMP_MARKER="$occupied_marker" WITNESS_REAL_MKTEMP="$occupied_real_mktemp" sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$leaf" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -ne 0 ]
        grep -Fxq PREFLIGHT_REACHED_MAKE "$leaf/build.log"
        [ "$(cat "$occupied_marker")" = allocation ]
        rm -rf -- "$leaf"
    done
done
printf 'PASS: twelve occupied non-directory result refusals and four repaired paths\n'

# Build allocation failure occurs after reserving results, but before invoking Make.
allocation_real_mktemp=$(command -v mktemp)
allocation_real_make=$(command -v make)
mkdir "$work/allocation-bin"
cat > "$work/allocation-bin/mktemp" <<'SH'
#!/bin/sh
if [ "$#" -eq 2 ] && [ "$1" = -d ] && [ "$2" = "$WITNESS_BUILD_TEMPLATE" ]; then
    printf 'allocation\n' >> "$WITNESS_ALLOCATION_MARKER"
    if [ "$WITNESS_ALLOCATION_FAIL" = yes ]; then
        echo SYNTHETIC_BUILD_ALLOCATION_FAILURE >&2
        exit 9
    fi
fi
exec "$WITNESS_REAL_MKTEMP" "$@"
SH
cat > "$work/allocation-bin/make" <<'SH'
#!/bin/sh
printf 'make\n' >> "$WITNESS_MAKE_MARKER"
exec "$WITNESS_REAL_MAKE" "$@"
SH
chmod +x "$work/allocation-bin/mktemp" "$work/allocation-bin/make"
(
    export PATH="$work/allocation-bin:$PATH"
    export WITNESS_REAL_MKTEMP="$allocation_real_mktemp" WITNESS_REAL_MAKE="$allocation_real_make"
    export WITNESS_BUILD_TEMPLATE="$src/.witness-build.XXXXXXXX"
    export WITNESS_ALLOCATION_MARKER="$work/allocation-marker" WITNESS_MAKE_MARKER="$work/make-marker"
    export WITNESS_ALLOCATION_FAIL=yes
    result=$work/allocation-results
    # Prime stale metadata and prove that a normal refresh changes index bytes.
    touch -t 200101010000 "$src/tracked"
    git -C "$src" update-index --refresh
    touch -t 200001010000 "$src/tracked"
    cp "$src/.git/index" "$work/allocation-index-before"
    cp "$work/allocation-index-before" "$work/allocation-index-refresh-control"
    GIT_INDEX_FILE="$work/allocation-index-refresh-control" git -C "$src" update-index --refresh
    if cmp -s "$work/allocation-index-before" "$work/allocation-index-refresh-control"; then
        echo 'Allocation lifecycle fixture failed to create stale index metadata' >&2
        exit 1
    fi
    cmp "$src/.git/index" "$work/allocation-index-before"
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$result" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -eq 9 ]
    grep -Fxq SYNTHETIC_BUILD_ALLOCATION_FAILURE "$work/stderr"
    [ "$(cat "$WITNESS_ALLOCATION_MARKER")" = allocation ]
    require_absent "$WITNESS_MAKE_MARKER"
    [ -d "$result" ] && [ ! -L "$result" ] || exit 1
    [ -z "$(ls -A -- "$result")" ]
    cmp "$src/.git/index" "$work/allocation-index-before"
    for leftover in "$src"/.witness-build.*; do require_absent "$leftover"; done
    # The failed reservation is not reusable, even after allocation recovers.
    export WITNESS_ALLOCATION_FAIL=no
    rm -- "$WITNESS_ALLOCATION_MARKER"
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$result" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -eq 2 ]
    require_absent "$WITNESS_ALLOCATION_MARKER"
    require_absent "$WITNESS_MAKE_MARKER"
    [ -z "$(ls -A -- "$result")" ]
    cmp "$src/.git/index" "$work/allocation-index-before"
    for leftover in "$src"/.witness-build.*; do require_absent "$leftover"; done
    # A fresh results path may proceed and clean its temporary build directory.
    rc=0
    sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$result-retry" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -eq 2 ]
    [ "$(cat "$WITNESS_ALLOCATION_MARKER")" = allocation ]
    [ "$(cat "$WITNESS_MAKE_MARKER")" = make ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$result-retry/build.log"
    require_absent "$result-retry/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/allocation-index-before"
    for leftover in "$src"/.witness-build.*; do require_absent "$leftover"; done
)
printf 'PASS: allocation failure, occupied reservation refusal and fresh retry\n'

# Refused inputs must not consume the requested fresh results directory.
for kind in wrong-input missing-input wrong-checkpoint directory-checkpoint; do
    checkpoint=$work/snapshot
    case "$kind" in
        wrong-input) printf 'wrong\n' > "$inputs/bzImage";;
        missing-input) rm -- "$inputs/bzImage";;
        wrong-checkpoint) checkpoint=$work/retry-wrong; printf 'wrong\n' > "$checkpoint";;
        directory-checkpoint) checkpoint=$work/retry-checkpoint-dir; mkdir "$checkpoint";;
    esac
    cp "$src/.git/index" "$work/input-refusal-index"
    invoke "$src" "$checkpoint"
    [ "$rc" -eq 3 ]
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/input-refusal-index"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    case "$kind" in
        wrong-input) grep -Fxq 'Input digest verification failed' "$work/stderr";;
    esac
    case "$kind" in
        wrong-input) [ "$(cat "$inputs/bzImage")" = wrong ];;
        missing-input) [ ! -e "$inputs/bzImage" ];;
        wrong-checkpoint) [ "$(cat "$checkpoint")" = wrong ];;
        directory-checkpoint) [ -d "$checkpoint" ];;
    esac
    printf 'fixture\n' > "$inputs/bzImage"
    # No removal or recreation of the requested results path before retry.
    control
done
printf 'PASS: four input refusals without output creation and four same-path retries\n'

# A checkpoint path that is absent, dangling or resolves to wrong bytes must
# allow retry using exactly the same argument and fresh results path.
for kind in absent dangling wrong-target directory-target; do
    target=$work/retry-target-$kind
    checkpoint=$target
    case "$kind" in
        dangling|wrong-target|directory-target)
            checkpoint=$work/retry-alias-$kind
            ln -s "$target" "$checkpoint";;
    esac
    case "$kind" in
        wrong-target) printf 'wrong\n' > "$target";;
        directory-target) mkdir "$target";;
    esac
    cp "$src/.git/index" "$work/checkpoint-index-before"
    reservation_invoke "$work/results" "$checkpoint"
    require_absent "$reservation_marker"
    [ "$rc" -eq 3 ]
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/checkpoint-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    case "$kind" in
        absent|dangling) [ ! -e "$target" ]; [ "$rc" -eq 3 ]; grep -Fxq 'Checkpoint path could not be resolved' "$work/stderr";;
        wrong-target) [ "$(cat "$target")" = wrong ]; grep -Fxq 'Checkpoint digest mismatch' "$work/stderr";;
        directory-target) [ -d "$target" ]; grep -Fxq 'Checkpoint must be a regular file' "$work/stderr"; rmdir "$target";;
    esac
    [ -z "$(git --no-optional-locks -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    cp -- "$work/snapshot" "$target"
    reservation_invoke "$work/results" "$checkpoint"
    [ "$(cat "$reservation_marker")" = allocation ]
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/serial.log"
    require_absent "$work/results/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/checkpoint-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -rf -- "$work/results"
    cmp "$work/snapshot" "$target"
    if [ "$kind" != absent ]; then
        [ -L "$checkpoint" ]
        [ "$(readlink "$checkpoint")" = "$target" ]
    fi
done
printf 'PASS: four checkpoint path refusals and four identical-argument retries\n'

# Line-ending conversion can mask changed source bytes in a Linux checkout.
control
for mode in true input; do
    git -C "$src" config core.autocrlf "$mode"
    printf 'original\r\n' > "$src/tracked"
    git -C "$src" add tracked
    [ -z "$(git -C "$src" status --porcelain=v1 --untracked-files=all --ignored)" ]
    cp "$src/tracked" "$work/crlf-expected"
    refuse "$src" 'Source digest mismatch'
    cmp "$src/tracked" "$work/crlf-expected"
    [ "$(git -C "$src" config core.autocrlf)" = "$mode" ]
    printf 'original\n' > "$src/tracked"
    git -C "$src" -c core.autocrlf=false -c core.eol=lf add tracked
    control
done
git -C "$src" config --unset core.autocrlf
control
printf 'PASS: two line-ending refusals and four clean controls\n'

# Local attributes can override core.eol or normalize arbitrary changed bytes.
control
for kind in eol filter; do
    case "$kind" in
        eol) printf 'tracked text eol=crlf\n' > "$src/.git/info/attributes"
            printf 'original\r\n' > "$src/tracked";;
        filter) printf 'tracked filter=fixture\n' > "$src/.git/info/attributes"
            git -C "$src" config filter.fixture.clean 'sed s/modified/original/'
            printf 'modified\n' > "$src/tracked";;
    esac
    git -C "$src" add tracked
    git -C "$src" -c core.autocrlf=false -c core.eol=lf diff --quiet HEAD
    [ -z "$(git -C "$src" status --porcelain)" ]
    cp "$src/tracked" "$work/raw-expected"
    cp "$src/.git/info/attributes" "$work/attributes-expected"
    refuse "$src" 'Source digest mismatch'
    cmp "$src/tracked" "$work/raw-expected"
    cmp "$src/.git/info/attributes" "$work/attributes-expected"
    if [ "$kind" = filter ]; then
        [ "$(git -C "$src" config filter.fixture.clean)" = 'sed s/modified/original/' ]
        git -C "$src" config --unset filter.fixture.clean
    fi
    rm "$src/.git/info/attributes"
    printf 'original\n' > "$src/tracked"
    git -C "$src" add tracked
    control
done
printf 'PASS: two raw blob refusals despite clean Git status and three clean controls\n'

# Exercise raw tree entry parsing and hashing across read-block boundaries.
# Add a separate synthetic pin; the actual witness commit is unchanged.
odd=$(printf 'binary\tname\npart')
mkdir "$src/nested"
binary=$src/nested/$odd
python3 -B - "$binary" <<'PY'
import sys
from pathlib import Path
Path(sys.argv[1]).write_bytes(bytes(range(256)) * 512 + b'\x7f')
PY
ln -s "nested/$odd" "$src/odd-link"
git -C "$src" add -- nested odd-link
git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm raw-fixture
pin=$(git -C "$src" rev-parse HEAD)
sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$pin/" "$here/reproduce-init.sh" > "$work/reproduce.sh"
cp "$binary" "$work/original-binary"
control
for offset in 0 65535 65536 131072; do
    python3 -B - "$binary" "$offset" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
data = bytearray(path.read_bytes())
data[int(sys.argv[2])] ^= 255
path.write_bytes(data)
PY
    cp "$binary" "$work/changed-binary"
    refuse "$src" 'Source digest mismatch'
    cmp "$binary" "$work/changed-binary"
    [ -L "$src/odd-link" ]
    cp "$work/original-binary" "$binary"
    control
done
printf 'PASS: four binary boundary refusals and five clean controls with literal tree paths\n'

# A symlink's raw target, not only the bytes it resolves to, is pinned.
for target in "./nested/$odd" "nested/../nested/$odd"; do
    rm -- "$src/odd-link"
    ln -s "$target" "$src/odd-link"
    cmp "$src/odd-link" "$work/original-binary"
    refuse "$src" 'Source digest mismatch'
    [ -L "$src/odd-link" ]
    [ "$(readlink "$src/odd-link")" = "$target" ]
    rm -- "$src/odd-link"
    ln -s "nested/$odd" "$src/odd-link"
    control
done
# Even byte-identical leaves cannot validate through a substituted directory.
mv -- "$src/nested" "$work/relocated-nested"
ln -s "$work/relocated-nested" "$src/nested"
cmp "$binary" "$work/original-binary"
refuse "$src" 'Source digest mismatch'
[ -L "$src/nested" ]
[ "$(readlink "$src/nested")" = "$work/relocated-nested" ]
cmp "$work/relocated-nested/$odd" "$work/original-binary"
rm -- "$src/nested"
mv -- "$work/relocated-nested" "$src/nested"
control
printf 'PASS: three raw tree identity refusals and three clean controls\n'

# Cover the inverse mode/type changes: removing execute permission from a
# pinned executable and replacing a regular file with a byte-identical alias.
printf 'executable fixture\n' > "$src/mode-fixture"
chmod 755 "$src/mode-fixture"
git -C "$src" -c core.filemode=true add -- mode-fixture
git -C "$src" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm mode-fixture
pin=$(git -C "$src" rev-parse HEAD)
sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$pin/" "$here/reproduce-init.sh" > "$work/reproduce.sh"
control
git -C "$src" config core.filemode false
chmod a-x "$src/mode-fixture"
[ -z "$(git -C "$src" status --porcelain)" ]
refuse "$src" 'Source digest mismatch'
[ ! -x "$src/mode-fixture" ]
[ "$(cat "$src/mode-fixture")" = 'executable fixture' ]
[ "$(git -C "$src" config core.filemode)" = false ]
chmod 755 "$src/mode-fixture"
git -C "$src" config core.filemode true
control
cp "$src/tracked" "$work/tracked-copy"
rm -- "$src/tracked"
ln -s "$work/tracked-copy" "$src/tracked"
cmp "$src/tracked" "$work/tracked-copy"
refuse "$src" 'Source digest mismatch'
[ -L "$src/tracked" ]
[ "$(readlink "$src/tracked")" = "$work/tracked-copy" ]
[ "$(cat "$work/tracked-copy")" = original ]
rm -- "$src/tracked"
cp "$work/tracked-copy" "$src/tracked"
control
printf 'PASS: two inverse mode/type refusals and three clean controls\n'

# A pinned regular file must not become a missing path, directory or FIFO.
# Bound each invocation so a regression cannot hang while opening the FIFO.
for kind in missing directory fifo; do
    rm -- "$src/tracked"
    case "$kind" in
        directory) mkdir "$src/tracked";;
        fifo) mkfifo "$src/tracked";;
    esac
    rc=0
    timeout 10s sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
    [ "$rc" -eq 4 ]
    [ ! -e "$work/results" ]
    grep -Fq 'Source digest mismatch' "$work/stderr"
    case "$kind" in
        missing) [ ! -e "$src/tracked" ];;
        directory) [ -d "$src/tracked" ]; rmdir "$src/tracked";;
        fifo) [ -p "$src/tracked" ]; rm -- "$src/tracked";;
    esac
    git -C "$src" checkout -- tracked
    [ "$(cat "$src/tracked")" = original ]
    control
done
printf 'PASS: three missing/special file refusals and three clean retries\n'

# Prove both early refusal and the identical-path retry reach the allocation
# boundary without relying on the later cleanup to hide transient builds.
checkpoint_observed_refusal() {
    cp "$src/.git/index" "$work/special-checkpoint-index-before"
    reservation_invoke "$work/results" "$1"
    [ "$rc" -eq 3 ]
    grep -Fxq "$2" "$work/stderr"
    require_absent "$reservation_marker"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/special-checkpoint-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
}
checkpoint_observed_control() {
    reservation_invoke "$work/results" "$1"
    [ "$(cat "$reservation_marker")" = allocation ]
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/serial.log"
    require_absent "$work/results/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/special-checkpoint-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -rf -- "$work/results"
}

# A failed checkpoint hash must be refused even if stdout holds a valid digest.
mkdir "$work/checkpoint-hash-bin"
checkpoint_real_sha256sum=$(command -v sha256sum)
cat > "$work/checkpoint-hash-bin/sha256sum" <<'SH'
#!/bin/sh
if [ "$#" -eq 0 ]; then
    printf 'hash called\n' >> "$CHECKPOINT_HASH_MARKER"
    if [ -n "${STAGED_PREFLIGHT_TRACE:-}" ]; then printf 'hash\n' >> "$STAGED_PREFLIGHT_TRACE"; fi
    if [ "$CHECKPOINT_HASH_MODE" = control ]; then exec "$CHECKPOINT_REAL_SHA256SUM"; fi
    if [ "$CHECKPOINT_HASH_MODE" = mismatch ]; then
        cat >/dev/null
        printf '%064d  -\n' 0
        exit 0
    fi
    case "$CHECKPOINT_HASH_MODE" in
        wrong_name|extra_record|bare_digest|blank_record|no_newline)
            record=$("$CHECKPOINT_REAL_SHA256SUM") || exit 8
            digest=${record%% *}
            case "$CHECKPOINT_HASH_MODE" in
                wrong_name) printf '%s  unexpected\n' "$digest";;
                extra_record) printf '%s\n%s\n' "$record" "$record";;
                blank_record) printf '%s\n\n' "$record";;
                no_newline) printf '%s' "$record";;
                bare_digest) printf '%s\n' "$digest";;
            esac
            exit 0;;
    esac
    if [ "$CHECKPOINT_HASH_MODE" = full ]; then
        "$CHECKPOINT_REAL_SHA256SUM" || exit 8
    fi
    exit 9
fi
exec "$CHECKPOINT_REAL_SHA256SUM" "$@"
SH
chmod +x "$work/checkpoint-hash-bin/sha256sum"
for hash_mode in empty full mismatch wrong_name extra_record bare_digest blank_record no_newline; do
    diagnostic="Checkpoint digest could not be read"
    case "$hash_mode" in mismatch|wrong_name|extra_record|bare_digest|blank_record|no_newline) diagnostic="Checkpoint digest mismatch";; esac
    rm -f -- "$work/checkpoint-hash-marker"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE="$hash_mode" CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$work/snapshot" "$diagnostic"
    [ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
    rm -f -- "$work/checkpoint-hash-marker"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$work/snapshot"
    [ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
done
printf 'PASS: two checkpoint hash failures, six invalid digest records and eight same-path retries\n'

# A failing canonicalizer must not be trusted even when it prints a valid path.
mkdir "$work/checkpoint-realpath-bin"
checkpoint_real_realpath=$(command -v realpath)
cat > "$work/checkpoint-realpath-bin/realpath" <<'SH'
#!/bin/sh
if [ "$#" -eq 3 ] && [ "$1" = -e ] && [ "$2" = -- ]; then
    printf 'resolve called\n' >> "$CHECKPOINT_RESOLVE_MARKER"
    if [ -n "${STAGED_PREFLIGHT_TRACE:-}" ]; then printf 'checkpoint\n' >> "$STAGED_PREFLIGHT_TRACE"; fi
    case "$CHECKPOINT_RESOLVE_MODE" in
        empty) exit 9 ;;
        full) "$CHECKPOINT_REAL_REALPATH" "$@" || exit 8; exit 9 ;;
    esac
fi
exec "$CHECKPOINT_REAL_REALPATH" "$@"
SH
chmod +x "$work/checkpoint-realpath-bin/realpath"
(
    export PATH="$work/checkpoint-realpath-bin:$work/checkpoint-hash-bin:$PATH"
    export CHECKPOINT_REAL_REALPATH="$checkpoint_real_realpath" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum"
    export CHECKPOINT_RESOLVE_MARKER="$work/checkpoint-resolve-marker" CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" CHECKPOINT_HASH_MODE=control
    for mode in empty full; do
        rm -f -- "$CHECKPOINT_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
        export CHECKPOINT_RESOLVE_MODE="$mode"
        checkpoint_observed_refusal "$work/snapshot" 'Checkpoint path could not be resolved'
        [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
        require_absent "$CHECKPOINT_HASH_MARKER"
        rm -- "$CHECKPOINT_RESOLVE_MARKER"
        export CHECKPOINT_RESOLVE_MODE=control
        checkpoint_observed_control "$work/snapshot"
        [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
        [ "$(cat "$CHECKPOINT_HASH_MARKER")" = 'hash called' ]
    done
)
printf 'PASS: two checkpoint canonicalizer failures before hashing and two same-path retries\n'

# Results resolution must likewise fail closed before hashing or reservation.
mkdir "$work/results-realpath-bin"
cat > "$work/results-realpath-bin/realpath" <<'SH'
#!/bin/sh
if [ "$#" -eq 3 ] && [ "$1" = -m ] && [ "$2" = -- ]; then
    printf 'resolve called\n' >> "$RESULTS_RESOLVE_MARKER"
    if [ -n "${STAGED_PREFLIGHT_TRACE:-}" ]; then printf 'results\n' >> "$STAGED_PREFLIGHT_TRACE"; fi
    case "$RESULTS_RESOLVE_MODE" in
        empty) exit 9 ;;
        full) "$CHECKPOINT_REAL_REALPATH" "$@" || exit 8; exit 9 ;;
    esac
fi
exec "$CHECKPOINT_REAL_REALPATH" "$@"
SH
chmod +x "$work/results-realpath-bin/realpath"
(
    export PATH="$work/results-realpath-bin:$work/checkpoint-hash-bin:$PATH"
    export CHECKPOINT_REAL_REALPATH="$checkpoint_real_realpath" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum"
    export RESULTS_RESOLVE_MARKER="$work/results-resolve-marker" CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" CHECKPOINT_HASH_MODE=control
    for mode in empty full; do
        rm -f -- "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
        export RESULTS_RESOLVE_MODE="$mode"
        cp "$src/.git/index" "$work/special-checkpoint-index-before"
        reservation_invoke "$work/results"
        [ "$rc" -eq 2 ]
        grep -Fxq 'Results path could not be resolved' "$work/stderr"
        [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
        require_absent "$CHECKPOINT_HASH_MARKER"
        require_absent "$reservation_marker"
        require_absent "$work/results"
        cmp "$src/.git/index" "$work/special-checkpoint-index-before"
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        rm -- "$RESULTS_RESOLVE_MARKER"
        export RESULTS_RESOLVE_MODE=control
        checkpoint_observed_control "$work/snapshot"
        [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
        [ "$(cat "$CHECKPOINT_HASH_MARKER")" = 'hash called' ]
    done
)
printf 'PASS: two results canonicalizer failures before hashing and two same-path retries\n'

mkdir "$work/combined-realpath-bin"
cat > "$work/combined-realpath-bin/realpath" <<'SH'
#!/bin/sh
if [ "$#" -eq 3 ] && [ "$2" = -- ]; then
    case "$1" in
        -e) exec "$CHECKPOINT_RESOLVER" "$@" ;;
        -m) exec "$RESULTS_RESOLVER" "$@" ;;
    esac
fi
exec "$CHECKPOINT_REAL_REALPATH" "$@"
SH
chmod +x "$work/combined-realpath-bin/realpath"
# When both resolvers fail, the checkpoint failure wins and results resolution
# is not attempted. Repair one fault at a time without changing the paths.
(
    export PATH="$work/combined-realpath-bin:$work/checkpoint-hash-bin:$PATH"
    export CHECKPOINT_REAL_REALPATH="$checkpoint_real_realpath" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum"
    export CHECKPOINT_RESOLVER="$work/checkpoint-realpath-bin/realpath" RESULTS_RESOLVER="$work/results-realpath-bin/realpath"
    export CHECKPOINT_RESOLVE_MARKER="$work/checkpoint-resolve-marker" RESULTS_RESOLVE_MARKER="$work/results-resolve-marker"
    export CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" CHECKPOINT_HASH_MODE=control
    rm -f -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
    export STAGED_PREFLIGHT_TRACE="$work/staged-preflight-trace"
    : > "$STAGED_PREFLIGHT_TRACE"
    cp -- "$work/snapshot" "$work/staged-snapshot-original"
    export CHECKPOINT_RESOLVE_MODE=full RESULTS_RESOLVE_MODE=full
    checkpoint_observed_refusal "$work/snapshot" 'Checkpoint path could not be resolved'
    [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
    cmp "$work/staged-snapshot-original" "$work/snapshot"
    require_absent "$RESULTS_RESOLVE_MARKER"
    printf 'checkpoint\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    : > "$STAGED_PREFLIGHT_TRACE"
    require_absent "$CHECKPOINT_HASH_MARKER"
    rm -- "$CHECKPOINT_RESOLVE_MARKER"
    export CHECKPOINT_RESOLVE_MODE=control
    reservation_invoke "$work/results"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results path could not be resolved' "$work/stderr"
    [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
    require_absent "$CHECKPOINT_HASH_MARKER"
    require_absent "$reservation_marker"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/special-checkpoint-index-before"
    printf 'checkpoint\nresults\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    : > "$STAGED_PREFLIGHT_TRACE"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER"
    cmp "$work/staged-snapshot-original" "$work/snapshot"
    export RESULTS_RESOLVE_MODE=control CHECKPOINT_HASH_MODE=full
    checkpoint_observed_refusal "$work/snapshot" 'Checkpoint digest could not be read'
    [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$CHECKPOINT_HASH_MARKER")" = 'hash called' ]
    printf 'checkpoint\nresults\nhash\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    : > "$STAGED_PREFLIGHT_TRACE"
    rm -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
    # Repair the hash utility itself, but refuse incorrect checkpoint bytes
    # even when both path resolvers and the digest command succeed.
    export CHECKPOINT_HASH_MODE=control
    cmp "$work/staged-snapshot-original" "$work/snapshot"
    # Include NUL and trailing newlines: shell command substitution cannot
    # establish byte-for-byte preservation of a binary checkpoint.
    printf 'snap\000ot\n\n' > "$work/staged-snapshot-incorrect"
    [ "$(wc -c < "$work/staged-snapshot-incorrect")" -eq "$(wc -c < "$work/staged-snapshot-original")" ]
    cp -- "$work/staged-snapshot-incorrect" "$work/snapshot"
    checkpoint_observed_refusal "$work/snapshot" 'Checkpoint digest mismatch'
    [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$CHECKPOINT_HASH_MARKER")" = 'hash called' ]
    cmp "$work/staged-snapshot-incorrect" "$work/snapshot"
    printf 'checkpoint\nresults\nhash\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    : > "$STAGED_PREFLIGHT_TRACE"
    cp -- "$work/staged-snapshot-original" "$work/snapshot"
    rm -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
    # Once the hash succeeds, an occupied results leaf must still prevent
    # private build allocation and preserve the existing results.
    mkdir -- "$work/results"
    printf 'preserve\n' > "$work/results/build.log"
    cp -- "$work/results/build.log" "$work/staged-existing-log"
    reservation_invoke "$work/results" "$work/snapshot"
    [ "$rc" -eq 2 ]
    grep -Fxq 'Results directory could not be reserved' "$work/stderr"
    printf 'checkpoint\nresults\nhash\nreserve\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    require_absent "$reservation_marker"
    cmp "$work/staged-existing-log" "$work/results/build.log"
    require_absent "$work/results/serial.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/RESULT-SHA256SUMS"
    cmp "$work/staged-snapshot-original" "$work/snapshot"
    cmp "$src/.git/index" "$work/special-checkpoint-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -- "$work/results/build.log"
    rmdir -- "$work/results"
    : > "$STAGED_PREFLIGHT_TRACE"
    rm -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
    # A successful reservation followed by allocation failure leaves only
    # the empty reserved directory; no build or success evidence may appear.
    # A nonzero allocator status is authoritative even if stdout names
    # an existing directory. Never use or remove that unrelated directory.
    unrelated=$work/allocation-unrelated
    mkdir -- "$unrelated"
    printf 'unrelated\000bytes\n\n' > "$unrelated/sentinel"
    cp -- "$unrelated/sentinel" "$work/allocation-sentinel-before"
    ln -s -- "$unrelated" "$work/allocation-alias"
    ln -s -- "$work/allocation-missing" "$work/allocation-dangling"
    for allocation_case in yes partial alias dangling false-success shaped-alias shaped-file shaped-missing shaped-dangling shaped-fifo shaped-punctuation shaped-extra-lf shaped-missing-lf shaped-nonempty shaped-newline shaped-find-failure shaped-child-dangling shaped-child-directory shaped-child-fifo shaped-child-hardlink shaped-dotfile; do
        STAGED_ALLOCATION_FAIL=$allocation_case
        STAGED_ALLOCATION_OUTPUT=$unrelated
        if [ "$allocation_case" = alias ]; then
            STAGED_ALLOCATION_FAIL=partial
            STAGED_ALLOCATION_OUTPUT=$work/allocation-alias
        elif [ "$allocation_case" = dangling ]; then
            STAGED_ALLOCATION_FAIL=partial
            STAGED_ALLOCATION_OUTPUT=$work/allocation-dangling
        elif [ "$allocation_case" = shaped-alias ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Alias123
            STAGED_ALLOCATION_PAYLOAD=$unrelated
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-file ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.File1234
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-sentinel-before
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-missing ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Miss1234
        elif [ "$allocation_case" = shaped-dangling ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Dang1234
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-missing
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-punctuation ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Abcd-123
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-sentinel-before
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-extra-lf ] || [ "$allocation_case" = shaped-missing-lf ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Frame123
        elif [ "$allocation_case" = shaped-find-failure ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Find1234
        elif [ "$allocation_case" = shaped-dotfile ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Dot12345
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-sentinel-before
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-child-hardlink ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Link1234
            STAGED_ALLOCATION_PAYLOAD=$unrelated/sentinel
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-child-fifo ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Pipe1234
        elif [ "$allocation_case" = shaped-child-directory ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Dir12345
        elif [ "$allocation_case" = shaped-child-dangling ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Child123
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-missing
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-newline ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Line1234
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-sentinel-before
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-nonempty ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Full1234
            STAGED_ALLOCATION_PAYLOAD=$work/allocation-sentinel-before
            export STAGED_ALLOCATION_PAYLOAD
        elif [ "$allocation_case" = shaped-fifo ]; then
            STAGED_ALLOCATION_OUTPUT=$src/.witness-build.Fifo1234
        fi
        export STAGED_ALLOCATION_FAIL STAGED_ALLOCATION_OUTPUT
        reservation_invoke "$work/results" "$work/snapshot"
        if [ "$allocation_case" = false-success ] || [ "$allocation_case" = shaped-punctuation ] || [ "$allocation_case" = shaped-extra-lf ] || [ "$allocation_case" = shaped-missing-lf ]; then
            [ "$rc" -eq 1 ]
            grep -Fxq 'Private build allocator returned an invalid path' "$work/stderr"
        elif [ "$allocation_case" = shaped-nonempty ] || [ "$allocation_case" = shaped-newline ] || [ "$allocation_case" = shaped-find-failure ] || [ "$allocation_case" = shaped-child-dangling ] || [ "$allocation_case" = shaped-child-directory ] || [ "$allocation_case" = shaped-child-fifo ] || [ "$allocation_case" = shaped-child-hardlink ] || [ "$allocation_case" = shaped-dotfile ]; then
            [ "$rc" -eq 1 ]
            grep -Fxq 'Private build allocator did not return an empty directory' "$work/stderr"
        elif [ "$allocation_case" = shaped-alias ] || [ "$allocation_case" = shaped-file ] || [ "$allocation_case" = shaped-missing ] || [ "$allocation_case" = shaped-dangling ] || [ "$allocation_case" = shaped-fifo ]; then
            [ "$rc" -eq 1 ]
            grep -Fxq 'Private build allocator did not return a real directory' "$work/stderr"
        else
            [ "$rc" -eq 9 ]
            grep -Fxq STAGED_ALLOCATION_FAILURE "$work/stderr"
        fi
        printf 'checkpoint\nresults\nhash\nreserve\nallocate\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
        [ "$(cat "$reservation_marker")" = allocation ]
        [ -d "$work/results" ] && [ ! -L "$work/results" ]
        [ -z "$(ls -A -- "$work/results")" ]
        cmp "$src/.git/index" "$work/special-checkpoint-index-before"
        cmp "$work/staged-snapshot-original" "$work/snapshot"
        case "$allocation_case" in
            shaped-alias)
                [ -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ "$(readlink "$STAGED_ALLOCATION_OUTPUT")" = "$unrelated" ]
                rm -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-file)
                [ -f "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT"
                rm -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-missing) require_absent "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-dangling)
                [ -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ "$(readlink "$STAGED_ALLOCATION_OUTPUT")" = "$work/allocation-missing" ]
                require_absent "$work/allocation-missing"
                rm -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-punctuation)
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT/sentinel"
                rm -- "$STAGED_ALLOCATION_OUTPUT/sentinel"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-find-failure|shaped-extra-lf|shaped-missing-lf)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-dotfile)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ -f "$STAGED_ALLOCATION_OUTPUT/.sentinel" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT/.sentinel" ]
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT/.sentinel"
                rm -- "$STAGED_ALLOCATION_OUTPUT/.sentinel"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-child-hardlink)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ "$STAGED_ALLOCATION_OUTPUT/child" -ef "$unrelated/sentinel" ]
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT/child"
                rm -- "$STAGED_ALLOCATION_OUTPUT/child"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-child-fifo)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ -p "$STAGED_ALLOCATION_OUTPUT/child" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT/child" ]
                rm -- "$STAGED_ALLOCATION_OUTPUT/child"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-child-directory)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ -d "$STAGED_ALLOCATION_OUTPUT/child" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT/child" ]
                rmdir -- "$STAGED_ALLOCATION_OUTPUT/child" "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-child-dangling)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                [ -L "$STAGED_ALLOCATION_OUTPUT/child" ]
                [ "$(readlink "$STAGED_ALLOCATION_OUTPUT/child")" = "$work/allocation-missing" ]
                require_absent "$work/allocation-missing"
                rm -- "$STAGED_ALLOCATION_OUTPUT/child"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-newline)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                name=$(printf '\n.'); name=${name%.}
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT/$name"
                rm -- "$STAGED_ALLOCATION_OUTPUT/$name"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-nonempty)
                [ -d "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                cmp "$work/allocation-sentinel-before" "$STAGED_ALLOCATION_OUTPUT/hidden"
                rm -- "$STAGED_ALLOCATION_OUTPUT/hidden"
                rmdir -- "$STAGED_ALLOCATION_OUTPUT" ;;
            shaped-fifo)
                [ -p "$STAGED_ALLOCATION_OUTPUT" ] && [ ! -L "$STAGED_ALLOCATION_OUTPUT" ]
                rm -- "$STAGED_ALLOCATION_OUTPUT" ;;
        esac
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        rmdir -- "$work/results"
        cmp "$work/allocation-sentinel-before" "$unrelated/sentinel"
        [ "$(ls -A -- "$unrelated")" = sentinel ]
        [ -L "$work/allocation-alias" ]
        [ "$(readlink "$work/allocation-alias")" = "$unrelated" ]
        [ -L "$work/allocation-dangling" ]
        [ "$(readlink "$work/allocation-dangling")" = "$work/allocation-missing" ]
        require_absent "$work/allocation-missing"
        : > "$STAGED_PREFLIGHT_TRACE"
        rm -- "$CHECKPOINT_RESOLVE_MARKER" "$RESULTS_RESOLVE_MARKER" "$CHECKPOINT_HASH_MARKER"
    done
    unset STAGED_ALLOCATION_FAIL STAGED_ALLOCATION_OUTPUT STAGED_ALLOCATION_PAYLOAD
    checkpoint_observed_control "$work/snapshot"
    cmp "$work/allocation-sentinel-before" "$unrelated/sentinel"
    [ "$(ls -A -- "$unrelated")" = sentinel ]
    [ -L "$work/allocation-alias" ]
    [ "$(readlink "$work/allocation-alias")" = "$unrelated" ]
    [ -L "$work/allocation-dangling" ]
    [ "$(readlink "$work/allocation-dangling")" = "$work/allocation-missing" ]
    require_absent "$work/allocation-missing"
    [ "$(cat "$CHECKPOINT_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$RESULTS_RESOLVE_MARKER")" = 'resolve called' ]
    [ "$(cat "$CHECKPOINT_HASH_MARKER")" = 'hash called' ]
    cmp "$work/staged-snapshot-original" "$work/snapshot"
    printf 'checkpoint\nresults\nhash\nreserve\nallocate\n' | cmp - "$STAGED_PREFLIGHT_TRACE"
    : > "$STAGED_PREFLIGHT_TRACE"
)
printf 'PASS: resolver and hash failure precedence, digest mismatch and staged same-path recovery\n'

# A FIFO checkpoint (including a symlink to it) must fail before hashing.
# Bound the command so a regression cannot wait indefinitely for a writer.
for kind in fifo alias; do
    target=$work/checkpoint-fifo-$kind
    mkfifo "$target"
    checkpoint=$target
    if [ "$kind" = alias ]; then
        checkpoint=$work/checkpoint-fifo-alias-path
        ln -s "$target" "$checkpoint"
    fi
    rm -f -- "$work/checkpoint-hash-marker"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint must be a regular file'
    require_absent "$work/checkpoint-hash-marker"
    [ -p "$target" ]
    rm -- "$target"
    cp -- "$work/snapshot" "$target"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
    [ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
    cmp "$work/snapshot" "$target"
    if [ "$kind" = alias ]; then
        [ -L "$checkpoint" ]
        [ "$(readlink "$checkpoint")" = "$target" ]
    fi
done
printf 'PASS: two FIFO checkpoint refusals and two identical-argument retries\n'

# A self-referential checkpoint link must also refuse with the stable status.
checkpoint=$work/checkpoint-loop
ln -s "$checkpoint" "$checkpoint"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint path could not be resolved'
require_absent "$work/checkpoint-hash-marker"
[ -L "$checkpoint" ]
[ "$(readlink "$checkpoint")" = "$checkpoint" ]
rm -- "$checkpoint"
ln -s "$work/snapshot" "$checkpoint"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
[ -L "$checkpoint" ]
[ "$(readlink "$checkpoint")" = "$work/snapshot" ]
printf 'PASS: checkpoint symlink loop refusal and identical-argument retry\n'

# A dangling checkpoint link must not be hashed or create output; repairing
# only the target must allow the exact same requested path to reach Make.
target=$work/checkpoint-dangling-target
checkpoint=$work/checkpoint-dangling-link
ln -s "$target" "$checkpoint"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint path could not be resolved'
require_absent "$work/checkpoint-hash-marker"
require_absent "$target"
[ -L "$checkpoint" ]
[ "$(readlink "$checkpoint")" = "$target" ]
cp -- "$work/snapshot" "$target"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
cmp "$work/snapshot" "$target"
[ -L "$checkpoint" ]
[ "$(readlink "$checkpoint")" = "$target" ]
printf 'PASS: dangling checkpoint refusal and identical-path retry\n'

# Resolve each relative link against its own parent, preserving a target
# whose final byte is a newline. Repair only the missing file.
mkdir -p "$work/checkpoint-relative/inner" "$work/checkpoint-relative/data"
relative_root=$work/checkpoint-relative
relative_name=$(printf 'snapshot\n.')
relative_name=${relative_name%.}
target=$relative_root/data/$relative_name
checkpoint=$relative_root/entry
ln -s inner/hop "$checkpoint"
ln -s "../data/$relative_name" "$relative_root/inner/hop"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint path could not be resolved'
require_absent "$work/checkpoint-hash-marker"
require_absent "$target"
[ -L "$checkpoint" ] && [ -L "$relative_root/inner/hop" ]
cp -- "$work/snapshot" "$target"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
cmp "$work/snapshot" "$target"
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$relative_root/inner/hop" && printf .)" = "$(printf '../data/%s\n.' "$relative_name")" ]
printf 'PASS: relative checkpoint chain and newline target repair\n'

# A relative chain ending at a newline-named FIFO must refuse before opening
# it for hashing; repair just the target while preserving both links.
mkdir -p "$work/relative-fifo/inner" "$work/relative-fifo/data"
fifo_root=$work/relative-fifo
fifo_name=$(printf 'checkpoint\n.')
fifo_name=${fifo_name%.}
target=$fifo_root/data/$fifo_name
checkpoint=$fifo_root/entry
ln -s inner/hop "$checkpoint"
ln -s "../data/$fifo_name" "$fifo_root/inner/hop"
mkfifo "$target"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint must be a regular file'
require_absent "$work/checkpoint-hash-marker"
[ -p "$target" ]
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$fifo_root/inner/hop" && printf .)" = "$(printf '../data/%s\n.' "$fifo_name")" ]
rm -- "$target"
cp -- "$work/snapshot" "$target"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
cmp "$work/snapshot" "$target"
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$fifo_root/inner/hop" && printf .)" = "$(printf '../data/%s\n.' "$fifo_name")" ]
printf 'PASS: relative newline FIFO checkpoint refusal and identical-path repair\n'

# A relative chain ending at a newline-named directory must refuse before opening
# it for hashing; repair just the target while preserving both links.
mkdir -p "$work/relative-dir/inner" "$work/relative-dir/data"
dir_root=$work/relative-dir
dir_name=$(printf 'checkpoint\n.')
dir_name=${dir_name%.}
target=$dir_root/data/$dir_name
checkpoint=$dir_root/entry
ln -s inner/hop "$checkpoint"
ln -s "../data/$dir_name" "$dir_root/inner/hop"
mkdir "$target"
printf 'keep\n' > "$target/sentinel"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint must be a regular file'
require_absent "$work/checkpoint-hash-marker"
[ -d "$target" ]
[ "$(cat "$target/sentinel")" = keep ]
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$dir_root/inner/hop" && printf .)" = "$(printf '../data/%s\n.' "$dir_name")" ]
rm -- "$target/sentinel"
rmdir -- "$target"
cp -- "$work/snapshot" "$target"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
cmp "$work/snapshot" "$target"
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$dir_root/inner/hop" && printf .)" = "$(printf '../data/%s\n.' "$dir_name")" ]
printf 'PASS: relative newline directory checkpoint refusal and identical-path repair\n'

# A relative symlink through a regular file cannot resolve its child.
# Repair only the obstructing component and retry the identical checkpoint.
mkdir -p "$work/checkpoint-enotdir/inner"
enotdir_root=$work/checkpoint-enotdir
printf 'keep\n' > "$enotdir_root/blocked"
checkpoint=$enotdir_root/entry
ln -s inner/hop "$checkpoint"
ln -s ../blocked/snapshot "$enotdir_root/inner/hop"
rm -f -- "$work/checkpoint-hash-marker"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint path could not be resolved'
require_absent "$work/checkpoint-hash-marker"
[ "$(cat "$enotdir_root/blocked")" = keep ]
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$enotdir_root/inner/hop")" = ../blocked/snapshot ]
mv -- "$enotdir_root/blocked" "$enotdir_root/saved"
mkdir "$enotdir_root/blocked"
cp -- "$work/snapshot" "$enotdir_root/blocked/snapshot"
PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
[ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
[ "$(cat "$enotdir_root/saved")" = keep ]
cmp "$work/snapshot" "$enotdir_root/blocked/snapshot"
[ "$(readlink "$checkpoint")" = inner/hop ]
[ "$(readlink "$enotdir_root/inner/hop")" = ../blocked/snapshot ]
printf 'PASS: relative checkpoint non-directory component refusal and retry\n'

# Directory checkpoint aliases must fail before output creation and preserve the target.
for kind in direct chain; do
    target=$work/checkpoint-dir-target-$kind
    mkdir "$target"
    printf 'keep\n' > "$target/sentinel"
    alias=$work/checkpoint-dir-alias-$kind
    ln -s "$target" "$alias"
    checkpoint=$alias
    if [ "$kind" = chain ]; then
        checkpoint=$work/checkpoint-dir-chain
        ln -s "$alias" "$checkpoint"
    fi
    rm -f -- "$work/checkpoint-hash-marker"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_refusal "$checkpoint" 'Checkpoint must be a regular file'
    require_absent "$work/checkpoint-hash-marker"
    [ "$(cat "$target/sentinel")" = keep ]
    [ "$(readlink "$alias")" = "$target" ]
    rm -- "$target/sentinel"
    rmdir "$target"
    cp -- "$work/snapshot" "$target"
    PATH="$work/checkpoint-hash-bin:$PATH" CHECKPOINT_REAL_SHA256SUM="$checkpoint_real_sha256sum" CHECKPOINT_HASH_MODE=control CHECKPOINT_HASH_MARKER="$work/checkpoint-hash-marker" checkpoint_observed_control "$checkpoint"
    [ "$(cat "$work/checkpoint-hash-marker")" = 'hash called' ]
    cmp "$work/snapshot" "$target"
    [ "$(readlink "$alias")" = "$target" ]
    if [ "$kind" = chain ]; then
        [ "$(readlink "$checkpoint")" = "$alias" ]
    fi
done
printf 'PASS: two directory alias refusals and two identical-argument retries\n'

# Both guest inputs must be regular files before digesting. Bound the negative
# invocation so a regression to reading a FIFO fails rather than hanging CI.
for input in bzImage initramfs.gz; do
    mv -- "$inputs/$input" "$work/original-$input"
    for kind in fifo directory missing linked-fifo; do
        case "$kind" in
            fifo) mkfifo "$inputs/$input";;
            directory) mkdir "$inputs/$input";;
            linked-fifo) mkfifo "$work/target-$input"; ln -s "$work/target-$input" "$inputs/$input";;
        esac
        cp "$src/.git/index" "$work/type-index-before"
        rc=0
        timeout 10 sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -eq 3 ]
        grep -Fxq "Input must be a regular file: $input" "$work/stderr"
        require_absent "$work/results"
        cmp "$src/.git/index" "$work/type-index-before"
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        case "$kind" in
            fifo) [ -p "$inputs/$input" ]; rm -- "$inputs/$input";;
            directory) [ -d "$inputs/$input" ]; rmdir "$inputs/$input";;
            missing) [ ! -e "$inputs/$input" ];;
            linked-fifo) [ -L "$inputs/$input" ]; [ -p "$work/target-$input" ]; rm -- "$inputs/$input" "$work/target-$input";;
        esac
        cp -- "$work/original-$input" "$inputs/$input"
        control
        cmp "$work/original-$input" "$inputs/$input"
        rm -- "$inputs/$input"
    done
    ln -s "$work/original-$input" "$inputs/$input"
    control
    [ -L "$inputs/$input" ]
    rm -- "$inputs/$input"
    mv -- "$work/original-$input" "$inputs/$input"
done
printf 'PASS: eight nonregular guest input refusals, eight retries and two regular symlink controls\n'


# Guest input aliases must retain their identity on refusal and same-path retry.
for input in bzImage initramfs.gz; do
    original=$work/link-original-$input
    target=$work/link-target-$input
    alias=$inputs/$input
    mv -- "$alias" "$original"
    ln -s "$target" "$alias"
    for kind in dangling directory loop; do
        case "$kind" in
            directory) mkdir "$target"; printf 'keep\n' > "$target/sentinel";;
            loop) ln -s "$alias" "$target";;
        esac
        cp "$src/.git/index" "$work/type-index-before"
        rc=0
        timeout 10s sh "$work/reproduce.sh" "$src" "$inputs" "$work/snapshot" "$work/results" > "$work/stdout" 2> "$work/stderr" || rc=$?
        [ "$rc" -eq 3 ]
        grep -Fxq "Input must be a regular file: $input" "$work/stderr"
        require_absent "$work/results"
        cmp "$src/.git/index" "$work/type-index-before"
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        [ -L "$alias" ]
        [ "$(readlink "$alias")" = "$target" ]
        case "$kind" in
            dangling) [ ! -e "$target" ]; [ ! -L "$target" ];;
            directory) [ "$(cat "$target/sentinel")" = keep ]; rm -- "$target/sentinel"; rmdir "$target";;
            loop) [ -L "$target" ]; [ "$(readlink "$target")" = "$alias" ]; rm -- "$target";;
        esac
        cp -- "$original" "$target"
        control
        cmp "$original" "$target"
        [ "$(readlink "$alias")" = "$target" ]
        rm -- "$target"
    done
    rm -- "$alias"
    mv -- "$original" "$alias"
done
printf 'PASS: six guest input alias refusals and six identical-argument retries\n'

# Verify that the observer also sees allocation after each digest repair.
digest_control() {
    cp "$src/.git/index" "$work/digest-control-index-before"
    reservation_invoke "$work/results"
    [ "$(cat "$reservation_marker")" = allocation ]
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/serial.log"
    require_absent "$work/results/RESULT-SHA256SUMS"
    cmp "$src/.git/index" "$work/digest-control-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    rm -rf -- "$work/results"
}
# Refuse a checkpoint manifest reader failure, even if it prints the correct digest.
mkdir "$work/checkpoint-awk-bin"
checkpoint_real_awk=$(command -v awk)
cat > "$work/checkpoint-awk-bin/awk" <<'SH'
#!/bin/sh
case "${2-}" in
    */evidence/CHECKPOINT-SHA256SUMS)
        if [ "$WITNESS_AWK_MODE" = control ]; then exec "$WITNESS_REAL_AWK" "$@"; fi
        if [ "$WITNESS_AWK_MODE" = partial ]; then "$WITNESS_REAL_AWK" "$@" || exit 18; fi
        echo 'synthetic checkpoint manifest read failure' >&2
        exit 17
        ;;
esac
exec "$WITNESS_REAL_AWK" "$@"
SH
chmod +x "$work/checkpoint-awk-bin/awk"
checkpoint_stage_sha=$(command -v sha256sum)
cat > "$work/checkpoint-awk-bin/sha256sum" <<'SH'
#!/bin/sh
if [ "$#" -eq 0 ]; then
    printf 'checkpoint hash called\n' >> "$WITNESS_CHECKPOINT_STAGE"
fi
exec "$WITNESS_REAL_SHA" "$@"
SH
chmod +x "$work/checkpoint-awk-bin/sha256sum"
for mode in empty partial; do
    rm -f -- "$work/checkpoint-awk-stage"
    cp "$src/.git/index" "$work/checkpoint-awk-index"
    PATH="$work/checkpoint-awk-bin:$PATH" WITNESS_REAL_AWK="$checkpoint_real_awk" WITNESS_AWK_MODE="$mode" WITNESS_REAL_SHA="$checkpoint_stage_sha" WITNESS_CHECKPOINT_STAGE="$work/checkpoint-awk-stage" reservation_invoke "$work/results"
    [ "$rc" -eq 3 ]
    require_absent "$work/checkpoint-awk-stage"
    grep -Fxq 'Checkpoint digest manifest could not be read' "$work/stderr"
    grep -Fxq 'synthetic checkpoint manifest read failure' "$work/stderr"
    require_absent "$reservation_marker"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/checkpoint-awk-index"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    PATH="$work/checkpoint-awk-bin:$PATH" WITNESS_REAL_AWK="$checkpoint_real_awk" WITNESS_AWK_MODE=control WITNESS_REAL_SHA="$checkpoint_stage_sha" WITNESS_CHECKPOINT_STAGE="$work/checkpoint-awk-stage" digest_control
    [ "$(cat "$work/checkpoint-awk-stage")" = 'checkpoint hash called' ]
    cmp "$src/.git/index" "$work/checkpoint-awk-index"
done
printf 'PASS: two checkpoint manifest read refusals before hashing and clean retries\n'

# A zero exit with identical malformed digest tokens is not verification.
mkdir "$work/checkpoint-shape-bin"
cat > "$work/checkpoint-shape-bin/awk" <<'SH'
#!/bin/sh
case "$2" in
    */evidence/CHECKPOINT-SHA256SUMS)
        if [ "$SHAPE_MODE" = control ]; then exec "$WITNESS_REAL_AWK" "$@"; fi
        printf '%s\n' "$SHAPE_TOKEN"
        exit 0;;
esac
exec "$WITNESS_REAL_AWK" "$@"
SH
cat > "$work/checkpoint-shape-bin/sha256sum" <<'SH'
#!/bin/sh
if [ "$#" -eq 0 ]; then
    printf 'checkpoint hash called\n' >> "$WITNESS_CHECKPOINT_STAGE"
    if [ "$SHAPE_MODE" != control ]; then
        printf '%s  -\n' "$SHAPE_TOKEN"
        exit 0
    fi
fi
exec "$WITNESS_REAL_SHA" "$@"
SH
chmod +x "$work/checkpoint-shape-bin/awk" "$work/checkpoint-shape-bin/sha256sum"
# Exercise both adjacent length boundaries and the exact lowercase-hex contract.
for token in '' short zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz \
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" \
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA" \
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" \
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"; do
    rm -f -- "$work/checkpoint-shape-stage"
    cp "$src/.git/index" "$work/checkpoint-shape-index"
    PATH="$work/checkpoint-shape-bin:$PATH" WITNESS_REAL_AWK="$checkpoint_real_awk" WITNESS_REAL_SHA="$checkpoint_stage_sha" WITNESS_CHECKPOINT_STAGE="$work/checkpoint-shape-stage" SHAPE_MODE=bad SHAPE_TOKEN="$token" reservation_invoke "$work/results"
    [ "$rc" -eq 3 ]
    grep -Fxq 'Checkpoint digest mismatch' "$work/stderr"
    require_absent "$work/checkpoint-shape-stage"
    require_absent "$reservation_marker"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/checkpoint-shape-index"
    PATH="$work/checkpoint-shape-bin:$PATH" WITNESS_REAL_AWK="$checkpoint_real_awk" WITNESS_REAL_SHA="$checkpoint_stage_sha" WITNESS_CHECKPOINT_STAGE="$work/checkpoint-shape-stage" SHAPE_MODE=control SHAPE_TOKEN= digest_control
    [ "$(cat "$work/checkpoint-shape-stage")" = 'checkpoint hash called' ]
done
printf 'PASS: malformed matching checkpoint tokens refused before hashing and clean retries\n'

# Correct digest output cannot override a failing verification command.
guest_hash_real=$(command -v sha256sum)
mkdir "$work/guest-hash-bin"
cat > "$work/guest-hash-bin/sha256sum" <<'SH'
#!/bin/sh
if [ "$#" -eq 2 ] && [ "$1" = -c ]; then
    case "$2" in
        */INPUT-SHA256SUMS)
            if [ "$GUEST_HASH_MODE" = control ]; then exec "$GUEST_HASH_REAL" "$@"; fi
            if [ "$GUEST_HASH_MODE" = complete ]; then
                "$GUEST_HASH_REAL" "$@" || exit $?
            fi
            echo SYNTHETIC_GUEST_HASH_FAILURE >&2
            exit 9;;
    esac
fi
exec "$GUEST_HASH_REAL" "$@"
SH
chmod +x "$work/guest-hash-bin/sha256sum"
# Instrument the next stage, including transient execution before refusal.
guest_hash_awk=$(command -v awk)
cat > "$work/guest-hash-bin/awk" <<'SH'
#!/bin/sh
case "${2-}" in
    */evidence/CHECKPOINT-SHA256SUMS) printf 'checkpoint manifest read\n' >> "$GUEST_HASH_STAGE_MARKER";;
esac
exec "$GUEST_HASH_REAL_AWK" "$@"
SH
chmod +x "$work/guest-hash-bin/awk"
for mode in silent complete; do
    rm -f -- "$work/guest-hash-stage"
    cp "$src/.git/index" "$work/guest-hash-index"
    cp "$inputs/bzImage" "$work/guest-hash-kernel"
    cp "$inputs/initramfs.gz" "$work/guest-hash-initramfs"
    PATH="$work/guest-hash-bin:$PATH" GUEST_HASH_MODE="$mode" GUEST_HASH_REAL="$guest_hash_real" GUEST_HASH_REAL_AWK="$guest_hash_awk" GUEST_HASH_STAGE_MARKER="$work/guest-hash-stage" LC_ALL=C reservation_invoke "$work/results"
    [ "$rc" -eq 3 ]
    require_absent "$work/guest-hash-stage"
    grep -Fxq SYNTHETIC_GUEST_HASH_FAILURE "$work/stderr"
    grep -Fxq 'Input digest verification failed' "$work/stderr"
    if [ "$mode" = complete ]; then
        grep -Fxq 'bzImage: OK' "$work/stdout"
        grep -Fxq 'initramfs.gz: OK' "$work/stdout"
    fi
    require_absent "$reservation_marker"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/guest-hash-index"
    cmp "$inputs/bzImage" "$work/guest-hash-kernel"
    cmp "$inputs/initramfs.gz" "$work/guest-hash-initramfs"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    PATH="$work/guest-hash-bin:$PATH" GUEST_HASH_MODE=control GUEST_HASH_REAL="$guest_hash_real" GUEST_HASH_REAL_AWK="$guest_hash_awk" GUEST_HASH_STAGE_MARKER="$work/guest-hash-stage" digest_control
    [ "$(cat "$work/guest-hash-stage")" = 'checkpoint manifest read' ]
done
printf 'PASS: two guest hash command refusals before checkpoint reads and clean same-path retries\n'

# A regular input (including an alias) must still match its pinned bytes.
# Keep the same input/output paths for the retry after restoring the contents.
for input in bzImage initramfs.gz; do
    original=$work/digest-original-$input
    target=$work/digest-target-$input
    alias=$inputs/$input
    mv -- "$alias" "$original"
    for kind in direct linked; do
        if [ "$kind" = linked ]; then
            ln -s "$target" "$alias"
        else
            target=$alias
        fi
        printf 'wrong\n' > "$target"
        cp "$src/.git/index" "$work/digest-index-before"
        LC_ALL=C reservation_invoke "$work/results"
        require_absent "$reservation_marker"
        [ "$rc" -eq 3 ]
        grep -Fxq 'Input digest verification failed' "$work/stderr"
        grep -Fxq "$input: FAILED" "$work/stdout"
        require_absent "$work/results"
        cmp "$src/.git/index" "$work/digest-index-before"
        for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
        [ "$(cat "$target")" = wrong ]
        if [ "$kind" = linked ]; then
            [ -L "$alias" ]
            [ "$(readlink "$alias")" = "$target" ]
        fi
        cp -- "$original" "$target"
        digest_control
        cmp "$original" "$target"
        if [ "$kind" = linked ]; then
            [ -L "$alias" ]
            [ "$(readlink "$alias")" = "$target" ]
            rm -- "$alias" "$target"
        else
            rm -- "$alias"
            target=$work/digest-target-$input
        fi
    done
    mv -- "$original" "$alias"
done
printf 'PASS: four guest input digest refusals and four same-path retries\n'

# Failure of the checkpoint digest must not be masked by valid guest digests.
# A repaired guest pair is not sufficient until the same checkpoint is repaired.
cp "$work/snapshot" "$work/combined-original-snapshot"
cp "$inputs/bzImage" "$work/combined-original-kernel"
printf 'wrong checkpoint\n' > "$work/snapshot"
printf 'wrong kernel\n' > "$inputs/bzImage"
cp "$src/.git/index" "$work/combined-index"
LC_ALL=C reservation_invoke "$work/results"
[ "$rc" -eq 3 ]
grep -Fxq 'Input digest verification failed' "$work/stderr"
require_absent "$reservation_marker"
require_absent "$work/results"
cmp "$src/.git/index" "$work/combined-index"
cp "$work/combined-original-kernel" "$inputs/bzImage"
LC_ALL=C reservation_invoke "$work/results"
[ "$rc" -eq 3 ]
grep -Fxq 'bzImage: OK' "$work/stdout"
grep -Fxq 'initramfs.gz: OK' "$work/stdout"
grep -Fxq 'Checkpoint digest mismatch' "$work/stderr"
require_absent "$reservation_marker"
require_absent "$work/results"
cmp "$src/.git/index" "$work/combined-index"
[ "$(cat "$work/snapshot")" = 'wrong checkpoint' ]
cp "$work/combined-original-snapshot" "$work/snapshot"
digest_control
cmp "$src/.git/index" "$work/combined-index"
printf 'PASS: independent guest and checkpoint digest failures and complete recovery\n'

# Both digests must pass; repairing only one must not create results.
for input in bzImage initramfs.gz; do
    cp -- "$inputs/$input" "$work/pair-original-$input"
done
for first in bzImage initramfs.gz; do
    case "$first" in
        bzImage) second=initramfs.gz;;
        initramfs.gz) second=bzImage;;
    esac
    printf 'wrong-first\n' > "$inputs/$first"
    printf 'wrong-second\n' > "$inputs/$second"
    cp "$src/.git/index" "$work/digest-index-before"
    LC_ALL=C reservation_invoke "$work/results"
    require_absent "$reservation_marker"
    [ "$rc" -eq 3 ]
        grep -Fxq 'Input digest verification failed' "$work/stderr"
    grep -Fxq 'bzImage: FAILED' "$work/stdout"
    grep -Fxq 'initramfs.gz: FAILED' "$work/stdout"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/digest-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    [ "$(cat "$inputs/$first")" = wrong-first ]
    [ "$(cat "$inputs/$second")" = wrong-second ]
    cp -- "$work/pair-original-$first" "$inputs/$first"
    cp "$src/.git/index" "$work/digest-index-before"
    LC_ALL=C reservation_invoke "$work/results"
    require_absent "$reservation_marker"
    [ "$rc" -eq 3 ]
        grep -Fxq 'Input digest verification failed' "$work/stderr"
    grep -Fxq "$first: OK" "$work/stdout"
    grep -Fxq "$second: FAILED" "$work/stdout"
    require_absent "$work/results"
    cmp "$src/.git/index" "$work/digest-index-before"
    for entry in "$src"/.witness-build.*; do require_absent "$entry"; done
    cmp "$work/pair-original-$first" "$inputs/$first"
    [ "$(cat "$inputs/$second")" = wrong-second ]
    cp -- "$work/pair-original-$second" "$inputs/$second"
    digest_control
    cmp "$work/pair-original-$first" "$inputs/$first"
    cmp "$work/pair-original-$second" "$inputs/$second"
done
printf 'PASS: four simultaneous/partial digest refusals and two complete recoveries\n'

# Local status preferences must not suppress freshness checks for build inputs.
git -C "$src" config --local status.showUntrackedFiles no
control
for name in untracked ignored.o; do
    mkdir "$src/status-preference-fixture"
    path=$src/status-preference-fixture/$name
    printf 'preserve\n' > "$path"
    # Git's ordinary status is clean under the deliberately weakened preference.
    [ -z "$(git -C "$src" status --porcelain=v1)" ]
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ "$(cat "$path")" = preserve ]
    [ "$(git -C "$src" config --local --get status.showUntrackedFiles)" = no ]
    rm -- "$path"
    rmdir "$src/status-preference-fixture"
    control
done
git -C "$src" config --local --unset status.showUntrackedFiles
printf 'PASS: hidden untracked and ignored paths refused, three clean controls\n'

# The worktree can match HEAD byte-for-byte while the index is dirty.
printf 'staged-only\n' > "$src/tracked"
git -C "$src" add -- tracked
git -C "$src" show HEAD:tracked > "$src/tracked"
git -C "$src" diff --quiet HEAD
[ "$(git -C "$src" show :tracked)" = staged-only ]
refuse "$src" 'Source checkout must be fresh (including ignored files)'
[ "$(git -C "$src" show :tracked)" = staged-only ]
[ "$(cat "$src/tracked")" = original ]
[ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
git -C "$src" reset -q HEAD -- tracked
control
printf 'PASS: staged-only divergence refused without discarding the staged blob, clean retry\n'

# A staged deletion with the original bytes restored as an untracked file also fails.
git -C "$src" rm -q -- tracked
printf 'original\n' > "$src/tracked"
refuse "$src" 'Source digest mismatch'
[ "$(cat "$src/tracked")" = original ]
[ -z "$(git -C "$src" ls-files -- tracked)" ]
git -C "$src" add -- tracked
control
# Intent-to-add must not pass, even if the empty file has no textual diff.
: > "$src/intent"
git -C "$src" add -N -- intent
refuse "$src" 'Source digest mismatch'
[ -f "$src/intent" ]
[ ! -s "$src/intent" ]
git -C "$src" reset -q HEAD -- intent
rm -- "$src/intent"
control
printf 'PASS: two remaining staged/index refusals and two clean retries\n'

# Unmerged index entries even when the worktree exactly matches HEAD.
original_blob=$(git -C "$src" rev-parse HEAD:tracked)
other_blob=$(printf 'other side\n' | git -C "$src" hash-object -w --stdin)
zero_blob=$(printf '%040d' 0)
printf '0 %s\ttracked\n100644 %s 1\ttracked\n100644 %s 2\ttracked\n100644 %s 3\ttracked\n' \
    "$zero_blob" "$original_blob" "$original_blob" "$other_blob" | git -C "$src" update-index --index-info
before=$(git -C "$src" ls-files -u -- tracked)
[ "$(printf '%s\n' "$before" | wc -l)" -eq 3 ]
[ "$(cat "$src/tracked")" = original ]
refuse "$src" 'Source checkout must be fresh (including ignored files)'
[ "$(git -C "$src" ls-files -u -- tracked)" = "$before" ]
[ "$(cat "$src/tracked")" = original ]
[ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
git -C "$src" reset -q HEAD -- tracked
control
printf 'PASS: unmerged index refused and preserved, clean retry\n'

# Staged mode/type changes must not be accepted even when the working tree
# matches the pinned tree exactly. Preserve the index until explicit repair.
for mode in 100755 120000; do
    blob=$(git -C "$src" rev-parse HEAD:tracked)
    git -C "$src" update-index --cacheinfo "$mode,$blob,tracked"
    before=$(git -C "$src" ls-files --stage -- tracked)
    [ "${before%% *}" = "$mode" ]
    [ ! -x "$src/tracked" ]
    [ ! -L "$src/tracked" ]
    [ "$(cat "$src/tracked")" = original ]
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ "$(git -C "$src" ls-files --stage -- tracked)" = "$before" ]
    [ ! -x "$src/tracked" ]
    [ ! -L "$src/tracked" ]
    [ "$(cat "$src/tracked")" = original ]
    [ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
    git -C "$src" reset -q HEAD -- tracked
    control
done
printf 'PASS: staged mode and type changes refused, preserved and clean retry\n'

# A staged rename must be rejected even if the pinned worktree is unchanged.
for original in tracked link; do
    git -C "$src" mv -- "$original" renamed
    mv -- "$src/renamed" "$src/$original"
    before=$(git -C "$src" ls-files --stage)
    [ -n "$(git -C "$src" diff --cached --name-only)" ]
    [ ! -e "$src/renamed" ]
    refuse "$src" 'Source digest mismatch'
    [ "$(git -C "$src" ls-files --stage)" = "$before" ]
    [ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
    [ "$(cat "$src/tracked")" = original ]
    [ "$(readlink "$src/link")" = tracked ]
    [ ! -e "$src/renamed" ]
    git -C "$src" reset -q HEAD -- "$original" renamed
    control
done
printf 'PASS: staged file and symlink rename refused, preserved and clean retry\n'

# Staged changes must remain visible even with both local mode preferences disabled.
git -C "$src" config --local core.filemode false
git -C "$src" config --local core.symlinks false
control
for mode in 100755 120000; do
    blob=$(git -C "$src" rev-parse HEAD:tracked)
    git -C "$src" update-index --cacheinfo "$mode,$blob,tracked"
    before=$(git -C "$src" ls-files --stage -- tracked)
    [ "${before%% *}" = "$mode" ]
    refuse "$src" 'Source checkout must be fresh (including ignored files)'
    [ "$(git -C "$src" ls-files --stage -- tracked)" = "$before" ]
    [ ! -x "$src/tracked" ]
    [ ! -L "$src/tracked" ]
    [ "$(cat "$src/tracked")" = original ]
    [ "$(git -C "$src" rev-parse HEAD)" = "$pin" ]
    [ "$(git -C "$src" config --local --get core.filemode)" = false ]
    [ "$(git -C "$src" config --local --get core.symlinks)" = false ]
    git -C "$src" reset -q HEAD -- tracked
    control
done
git -C "$src" config --local core.filemode true
git -C "$src" config --local --unset core.symlinks
printf 'PASS: two staged mode/type refusals under weak preferences and three clean controls\n'

# A source directory without a verifiable checkout must use the source failure contract.
mkdir "$work/not-a-worktree" "$work/bare-source" "$work/unborn-source"
printf 'preserve\n' > "$work/not-a-worktree/marker"
git -C "$work/bare-source" init -q --bare
git -C "$work/unborn-source" init -q
refuse "$work/not-a-worktree" 'Source must be the worktree root'
[ "$(cat "$work/not-a-worktree/marker")" = preserve ]
[ ! -e "$work/not-a-worktree/.git" ]
control
refuse "$work/bare-source" 'Source must be the worktree root'
[ "$(git -C "$work/bare-source" rev-parse --is-bare-repository)" = true ]
control
refuse "$work/unborn-source" 'Source digest mismatch'
[ -z "$(git -C "$work/unborn-source" ls-files --stage)" ]
if git -C "$work/unborn-source" rev-parse --verify HEAD >/dev/null 2>&1; then exit 1; fi
control
printf 'PASS: three invalid source identities refused and three clean controls\n'

# Unresolvable directory arguments retain source/input refusal categories and
# do not reserve the results path. Retry with exactly the same arguments.
for kind in source inputs; do
    case "$kind" in
        source) dir=$src; expected_rc=4; expected_message='Source directory could not be resolved';;
        inputs) dir=$inputs; expected_rc=3; expected_message='Inputs directory could not be resolved';;
    esac
    for invalid in absent regular dangling loop; do
        mv -- "$dir" "$dir.saved"
        case "$invalid" in
            regular) printf 'keep\n' > "$dir";;
            dangling) ln -s "$dir.missing" "$dir";;
            loop) ln -s "$dir" "$dir";;
        esac
        invoke "$src"
        [ "$rc" -eq "$expected_rc" ]
        [ ! -e "$work/results" ]
        grep -Fxq "$expected_message" "$work/stderr"
        case "$invalid" in
            absent) [ ! -e "$dir" ] && [ ! -L "$dir" ];;
            regular) [ "$(cat "$dir")" = keep ]; rm -- "$dir";;
            dangling) [ "$(readlink "$dir")" = "$dir.missing" ]; rm -- "$dir";;
            loop) [ "$(readlink "$dir")" = "$dir" ]; rm -- "$dir";;
        esac
        mv -- "$dir.saved" "$dir"
        control
    done
done
printf 'PASS: eight unresolved directory refusals and eight identical-argument retries\n'

# The preflight fixture intentionally fails its build. Dry-run or injected
# makefiles must not suppress the real recipe, and private build dirs are removed.
printf '$(error unexpected inherited makefile)\n' > "$work/foreign.mk"
control
for assignment in MAKEFLAGS=-n MAKEFLAGS=-t MAKEFLAGS=-q MFLAGS=-n GNUMAKEFLAGS=-n GNUMAKEFLAGS=-t GNUMAKEFLAGS=-q MAKEOVERRIDES=SYNTHETIC_OVERRIDE "MAKEFILES=$work/foreign.mk" MAKELEVEL=1 MAKELEVEL=9 'CC=false' 'CFLAGS=SYNTHETIC_BAD_CFLAGS' "BUILD_DIR=$work/ambient-build" 'CPPFLAGS=-include missing-witness-header' 'LDFLAGS=-Wl,--missing-witness-link-option' "CPATH=$work/ambient headers" "C_INCLUDE_PATH=$work/ambient headers" "GCC_EXEC_PREFIX=$work/ambient tools/" "COMPILER_PATH=$work/ambient tools" "LIBRARY_PATH=$work/ambient libraries" "LD_RUN_PATH=$work/ambient runtime libraries" GNUTARGET=not-a-bfd-target GCC_COMPARE_DEBUG=-fnot-a-real-option "DEPENDENCIES_OUTPUT=$work/ambient-deps" "SUNPRO_DEPENDENCIES=$work/ambient-deps"; do
    (export "$assignment"; control)
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    control
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
done
printf 'PASS: twenty-six inherited Make or build environment overrides ignored and twenty-seven clean controls\n'

# Ignore-errors mode can run the recipe yet report success. Refusal must
# occur at the build, not later when the missing replay artifact is checked.
for variable in MAKEFLAGS GNUMAKEFLAGS; do
    cp "$src/.git/index" "$work/ignore-errors-index-before"
    (
        export "$variable=-i"
        invoke "$src"
        [ "$rc" -eq 2 ]
        grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
        require_absent "$work/results/replay.log"
        require_absent "$work/results/serial.log"
        rm -rf -- "$work/results"
    )
    cmp "$src/.git/index" "$work/ignore-errors-index-before"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
    cp "$src/.git/index" "$work/ignore-errors-index-before"
    invoke "$src"
    [ "$rc" -eq 2 ]
    grep -Fxq PREFLIGHT_REACHED_MAKE "$work/results/build.log"
    require_absent "$work/results/replay.log"
    require_absent "$work/results/serial.log"
    rm -rf -- "$work/results"
    cmp "$src/.git/index" "$work/ignore-errors-index-before"
    [ -z "$(git -C "$src" status --porcelain --untracked-files=all --ignored)" ]
done
printf 'PASS: two inherited ignore-errors modes refused at build and two clean controls\n'

# Synthetic replay lifecycle only: no guest execution or real witness evidence.
(
    lifecycle=$work/lifecycle
    mkdir -p "$lifecycle/source/evidence" "$lifecycle/inputs"
    source=$lifecycle/source
    guest=$lifecycle/inputs
    printf 'synthetic kernel\n' > "$guest/bzImage"
    printf 'synthetic initramfs\n' > "$guest/initramfs.gz"
    printf 'synthetic checkpoint\n' > "$lifecycle/snapshot"
    (cd "$guest"; sha256sum bzImage initramfs.gz) > "$source/evidence/INPUT-SHA256SUMS"
    sha256sum "$lifecycle/snapshot" > "$source/evidence/CHECKPOINT-SHA256SUMS"
    printf 'synthetic serial\n' > "$source/evidence/serial.log"
    printf 'synthetic trace\n' > "$source/evidence/replay.log"
    cat > "$source/replay-fixture.sh" <<'FIXTURE'
#!/bin/sh
printf 'synthetic serial\n'
printf 'synthetic trace\n' >&2
exit 3
FIXTURE
    printf '%s\n\t%s\n\t%s\n' '$(BUILD_DIR)/linux-replay:' '@cp replay-fixture.sh "$@"' '@chmod +x "$@"' > "$source/Makefile"
    printf '%s\n' 'import pathlib, sys' 'assert sys.argv[3:] == ["--expect", "confirmed"]' 'assert pathlib.Path(sys.argv[2]).read_bytes() == b"synthetic serial\n"' > "$source/verify_init_witness.py"
    mkdir "$lifecycle/ambient-python"
    printf '%s\n' 'raise RuntimeError("ambient hashlib must not be imported")' > "$lifecycle/ambient-python/hashlib.py"
    git -C "$source" init -q
    for outcome in success mismatch wrong-exit verifier-refusal assert-refusal recovery; do
        # Reset all fixture-specific inputs before changing one failure condition.
        printf 'synthetic trace\n' > "$source/evidence/replay.log"
        sed -i 's/^exit [0-9]*$/exit 3/' "$source/replay-fixture.sh"
        sed -i '/^raise SystemExit(9)$/d; /^assert False$/d' "$source/verify_init_witness.py"
        case "$outcome" in
            mismatch) printf 'different expected trace\n' > "$source/evidence/replay.log";;
            wrong-exit) sed -i 's/^exit 3$/exit 0/' "$source/replay-fixture.sh";;
            verifier-refusal) printf '%s\n' 'raise SystemExit(9)' >> "$source/verify_init_witness.py";;
            assert-refusal) printf '%s\n' 'assert False' >> "$source/verify_init_witness.py";;
        esac
        git -C "$source" add .
        git -C "$source" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm "$outcome"
        fixture_pin=$(git -C "$source" rev-parse HEAD)
        sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$fixture_pin/" "$here/reproduce-init.sh" > "$lifecycle/reproduce.sh"
        result=$lifecycle/$outcome
        rc=0
        if [ "$outcome" = recovery ]; then
            sh "$lifecycle/reproduce.sh" "$source" "$guest" "$lifecycle/snapshot" "$result" > "$lifecycle/stdout" 2> "$lifecycle/stderr" || rc=$?
        else
            PYTHONOPTIMIZE=1 PYTHONPATH="$lifecycle/ambient-python" sh "$lifecycle/reproduce.sh" "$source" "$guest" "$lifecycle/snapshot" "$result" > "$lifecycle/stdout" 2> "$lifecycle/stderr" || rc=$?
        fi
        cmp "$source/evidence/serial.log" "$result/serial.log"
        [ -z "$(git -C "$source" status --porcelain --untracked-files=all --ignored)" ]
        [ "$(git -C "$source" rev-parse HEAD)" = "$fixture_pin" ]
        if [ "$outcome" = success ] || [ "$outcome" = recovery ]; then
            [ "$rc" -eq 0 ]
            cmp "$source/evidence/replay.log" "$result/replay.log"
            (cd "$result"; require_manifest_file RESULT-SHA256SUMS; sha256sum -c RESULT-SHA256SUMS)
        else
            [ "$rc" -ne 0 ]
            require_absent "$result/RESULT-SHA256SUMS"
            [ "$(cat "$result/replay.log")" = 'synthetic trace' ]
            if [ "$outcome" = assert-refusal ]; then
                grep -Fq AssertionError "$lifecycle/stderr"
            fi
        fi
    done
)
printf 'PASS: synthetic isolated Python checks, cleanup and evidence publication across success, four failures and recovery\n'

# Synthetic matching logs alone cannot qualify a replay with the wrong exit
# status or a rejected verifier. Preserve the logs but never publish a manifest.
# Conversely, a successful verifier cannot override differing reference logs.
(
    lifecycle=$work/rejected-lifecycle
    source=$lifecycle/source
    guest=$lifecycle/inputs
    mkdir -p "$source/evidence" "$guest"
    printf 'kernel\n' > "$guest/bzImage"
    printf 'initramfs\n' > "$guest/initramfs.gz"
    printf 'checkpoint\n' > "$lifecycle/snapshot"
    (cd "$guest"; sha256sum bzImage initramfs.gz) > "$source/evidence/INPUT-SHA256SUMS"
    sha256sum "$lifecycle/snapshot" > "$source/evidence/CHECKPOINT-SHA256SUMS"
    printf 'serial\n' > "$source/evidence/serial.log"
    printf 'trace\n' > "$source/evidence/replay.log"
    printf '%s\n\t%s\n\t%s\n' '$(BUILD_DIR)/linux-replay:' '@cp replay-fixture.sh "$@"' '@chmod +x "$@"' > "$source/Makefile"
    git -C "$source" init -q
    mkdir "$lifecycle/hash-bin"
    REAL_SHA256SUM=$(command -v sha256sum)
    export REAL_SHA256SUM
    cat > "$lifecycle/hash-bin/sha256sum" <<'SH'
#!/bin/sh
# Only intercept the stdin hash of the already-published manifest.
if [ "$#" -eq 0 ] && [ -f RESULT-SHA256SUMS ]; then
    case "${FINAL_HASH_FAULT-}" in
        error) "$REAL_SHA256SUM" || exit $?; exit 9;;
        empty) cat >/dev/null; exit 0;;
        malformed) cat >/dev/null; printf 'invalid digest\n'; exit 0;;
        extra-lf) "$REAL_SHA256SUM" || exit $?; printf '\n'; exit 0;;
        missing-lf) digest=$("$REAL_SHA256SUM") || exit $?; printf '%s' "$digest"; exit 0;;
    esac
fi

if [ -n "${FINAL_HASH_FAULT-}" ]; then exec "$REAL_SHA256SUM" "$@"; fi

if [ "$#" -eq 0 ] && [ ! -e RESULT-SHA256SUMS ] && [ -n "${PRE_HASH_FAULT-}" ]; then
    for candidate in .RESULT-SHA256SUMS.*; do
        [ -f "$candidate" ] || continue
        case "$PRE_HASH_FAULT" in
            error) "$REAL_SHA256SUM" || exit $?; exit 9;;
            extra-lf) "$REAL_SHA256SUM" || exit $?; printf '\n'; exit 0;;
            missing-lf) digest=$("$REAL_SHA256SUM") || exit $?; printf '%s' "$digest"; exit 0;;
        esac
    done
fi
if [ -n "${PRE_HASH_FAULT-}" ]; then exec "$REAL_SHA256SUM" "$@"; fi



if [ "$#" -eq 3 ] && [ "$1" = build.log ] && [ "$2" = serial.log ] && [ "$3" = replay.log ]; then
    case "${INVALID_MANIFEST_HASH-}" in
        duplicate) "$REAL_SHA256SUM" "$1" "$1" "$3"; exit 0;;
        reordered) "$REAL_SHA256SUM" "$2" "$1" "$3"; exit 0;;
        malformed) "$REAL_SHA256SUM" "$@" | sed '1s/^./z/'; exit 0;;
        extra) "$REAL_SHA256SUM" "$@" "$1"; exit 0;;
        missing-lf) "$REAL_SHA256SUM" "$@" | head -c -1; exit 0;;
        wrong-digest) "$REAL_SHA256SUM" "$@" | sed '1s/^0/Z/; 1s/^[1-9a-f]/0/; 1s/^Z/1/'; exit 0;;
    esac
    if [ "${PARTIAL_MANIFEST_HASH-}" = 1 ]; then
        "$REAL_SHA256SUM" "$1"
        exit 0
    fi
    if [ "${FULL_MANIFEST_HASH-}" = 1 ]; then
        "$REAL_SHA256SUM" "$@"
    else
        "$REAL_SHA256SUM" "$1"
    fi
    echo SYNTHETIC_MANIFEST_HASH_FAILURE >&2
    exit 9
fi
exec "$REAL_SHA256SUM" "$@"
SH
    chmod +x "$lifecycle/hash-bin/sha256sum"
    mkdir "$lifecycle/mktemp-bin" "$lifecycle/mv-bin"
    REAL_MKTEMP=$(command -v mktemp)
    REAL_MV=$(command -v mv)
    export REAL_MKTEMP REAL_MV
    cat > "$lifecycle/mktemp-bin/mktemp" <<'SH'
#!/bin/sh
if [ "$#" -eq 1 ] && [ "$1" = .RESULT-SHA256SUMS.XXXXXXXX ]; then
    case "${BAD_MANIFEST_TYPE-}" in
        missing) :;;
        failed-path) printf 'foreign bytes\n' > .RESULT-SHA256SUMS.abcd1234
            printf '%s\n' .RESULT-SHA256SUMS.abcd1234
            echo SYNTHETIC_MANIFEST_MKTEMP_FAILURE >&2
            exit 9;;
        nonempty) printf 'foreign bytes\n' > .RESULT-SHA256SUMS.abcd1234;;
        symlink) ln -s "$FOREIGN_MANIFEST_PATH" .RESULT-SHA256SUMS.abcd1234;;
        hardlink) ln "$EMPTY_MANIFEST_PATH" .RESULT-SHA256SUMS.abcd1234;;
        directory) mkdir .RESULT-SHA256SUMS.abcd1234;;
        fifo) mkfifo .RESULT-SHA256SUMS.abcd1234;;
    esac
    if [ -n "${BAD_MANIFEST_TYPE-}" ]; then
        printf '%s\n' .RESULT-SHA256SUMS.abcd1234
        exit 0
    fi
    if [ "${BAD_MANIFEST_SUFFIX-}" = 1 ]; then
        : > .RESULT-SHA256SUMS.abcd-123
        printf "%s\n" .RESULT-SHA256SUMS.abcd-123
        exit 0
    fi
    if [ -n "${FOREIGN_MANIFEST_PATH-}" ]; then
        printf '%s\n' "$FOREIGN_MANIFEST_PATH"
        exit 0
    fi
    echo SYNTHETIC_MANIFEST_MKTEMP_FAILURE >&2
    exit 9
fi
exec "$REAL_MKTEMP" "$@"
SH
    cat > "$lifecycle/mv-bin/mv" <<'SH'
#!/bin/sh
if [ "$#" -eq 4 ] && [ "$1" = -T ] && [ "$2" = -- ] && [ "$4" = RESULT-SHA256SUMS ]; then
    case "$3" in
        .RESULT-SHA256SUMS.*)
            if [ "${MANIFEST_MV_NOOP-}" = 1 ]; then exit 0; fi
            case "${MANIFEST_MV_BAD_TYPE-}" in
                directory) mkdir "$4"; "$REAL_MV" -- "$3" "$4/saved-manifest"; exit 0;;
                symlink) "$REAL_MV" -- "$3" saved-manifest; ln -s saved-manifest "$4"; exit 0;;
                hardlink) "$REAL_MV" -- "$3" saved-manifest; ln saved-manifest "$4"; exit 0;;
                replacement) "$REAL_MV" -- "$3" saved-manifest; printf "foreign replacement\n" > "$4"; exit 0;;
                log-mutation) "$REAL_MV" "$@" || exit $?; printf 'changed replay log\n' > replay.log; exit 0;;
                mutation) cp -- "$3" saved-manifest; "$REAL_MV" "$@" || exit $?; printf "foreign mutation\n" > "$4"; exit 0;;
            esac
            echo SYNTHETIC_MANIFEST_MV_FAILURE >&2; exit 9;;
    esac
fi
exec "$REAL_MV" "$@"
SH
    chmod +x "$lifecycle/mktemp-bin/mktemp" "$lifecycle/mv-bin/mv"
    mkdir "$lifecycle/stat-bin"
    REAL_STAT=$(command -v stat)
    export REAL_STAT
    cat > "$lifecycle/stat-bin/stat" <<'SH'
#!/bin/sh
# Fault only the final identity read, after real allocation and rename.
if [ "$#" -eq 4 ] && [ "$1" = -c ] && [ "$2" = '%d:%i' ] && [ "$3" = -- ] && [ "$4" = RESULT-SHA256SUMS ]; then
    if [ "${FINAL_IDENTITY_ERROR-}" = 1 ]; then "$REAL_STAT" "$@" || exit $?; exit 9; fi
    if [ "${FINAL_IDENTITY_INVALID+x}" = x ]; then printf '%s\n' "$FINAL_IDENTITY_INVALID"; exit 0; fi
fi
if [ "$#" -eq 4 ] && [ "$1" = -c ] && [ "$2" = '%d:%i' ] && [ "$3" = -- ] && [ "${BAD_IDENTITY+x}" = x ]; then
    case "$4" in
        .RESULT-SHA256SUMS.*|RESULT-SHA256SUMS)
            case "${IDENTITY_FRAME-}" in
                extra) printf '1:2\n\n';;
                missing) printf '1:2';;
                *) printf '%s\n' "$BAD_IDENTITY";;
            esac
            exit 0;;
    esac
fi
if [ "$#" -eq 4 ] && [ "$1" = -c ] && [ "$2" = %h ] && [ "$3" = -- ] && [ "${BAD_IDENTITY+x}" != x ]; then
    case "$4" in
    RESULT-SHA256SUMS)
        if [ "${FINAL_LINK_FRAME-}" = extra ]; then printf '1\n\n'; exit 0; fi
        if [ "${FINAL_LINK_FRAME-}" = missing ]; then printf '1'; exit 0; fi
        if [ "${FINAL_STAT_ERROR-}" = 1 ]; then printf '1\n'; exit 9; fi
        if [ "${FINAL_STAT_INVALID+x}" = x ]; then printf '%s\n' "$FINAL_STAT_INVALID"; exit 0; fi;;
    .RESULT-SHA256SUMS.*)
        if [ -n "${FINAL_LINK_FRAME-}" ] || [ "${FINAL_STAT_ERROR-}" = 1 ] || [ "${FINAL_STAT_INVALID+x}" = x ] || [ "${FINAL_IDENTITY_ERROR-}" = 1 ] || [ "${FINAL_IDENTITY_INVALID+x}" = x ]; then exec "$REAL_STAT" "$@"; fi
        if [ "${TEMP_LINK_FRAME-}" = extra ]; then printf '1\n\n'; exit 0; fi
        if [ "${TEMP_LINK_FRAME-}" = missing ]; then printf '1'; exit 0; fi
        if [ "${STAT_INVALID_COUNT+x}" = x ]; then printf '%s\n' "$STAT_INVALID_COUNT"; exit 0; fi
        if [ "${STAT_FALSE_SUCCESS:-0}" = 1 ]; then printf '1\n'; fi
        echo SYNTHETIC_MANIFEST_STAT_FAILURE >&2; exit 9;;
    esac
fi
exec "$REAL_STAT" "$@"
SH
    chmod +x "$lifecycle/stat-bin/stat"
    mkdir "$lifecycle/rm-bin"
    REAL_RM=$(command -v rm)
    export REAL_RM
    cat > "$lifecycle/rm-bin/rm" <<'SH'
#!/bin/sh
if [ "${MANIFEST_CLEANUP_FORBIDDEN-}" = 1 ]; then
    case "${3-}" in
        .RESULT-SHA256SUMS.*) echo SYNTHETIC_UNNECESSARY_MANIFEST_CLEANUP >&2; exit 9;;
    esac
fi
if [ "$#" -eq 3 ] && [ "$1" = -rf ] && [ "$2" = -- ]; then
    case "$3" in
        */.witness-build.*)
            if [ -n "${CLEANUP_MARKER-}" ] && [ ! -e "$CLEANUP_MARKER" ]; then
                : > "$CLEANUP_MARKER"
                if [ "${CLEANUP_NOOP-}" = 1 ]; then
                    echo SYNTHETIC_BUILD_CLEANUP_NOOP >&2
                    exit 0
                fi
                echo SYNTHETIC_BUILD_CLEANUP_FAILURE >&2
                exit 9
            fi;;
    esac
fi
exec "$REAL_RM" "$@"
SH
    chmod +x "$lifecycle/rm-bin/rm"
    printf 'foreign sentinel\n' > "$lifecycle/foreign-manifest"
    cp "$lifecycle/foreign-manifest" "$lifecycle/foreign-before"
    : > "$lifecycle/empty-manifest"
    for outcome in exit0 exit2 exit4 verifier mismatch-serial mismatch-trace mismatch-both hash-error hash-full-error hash-partial-success hash-duplicate hash-reordered hash-malformed hash-extra hash-wrong-digest hash-missing-lf mktemp-error mktemp-foreign mktemp-suffix mktemp-nonempty mktemp-symlink mktemp-hardlink mktemp-directory mktemp-fifo mktemp-missing mktemp-failed-path stat-error stat-error-count stat-empty-count stat-multiple-count stat-malformed-count stat-extra-newline stat-missing-newline identity-malformed identity-extra-colon identity-empty-device identity-extra-newline identity-missing-newline mv-error mv-noop mv-directory mv-symlink mv-hardlink mv-replacement mv-mutation mv-log-mutation final-stat-error final-stat-empty final-stat-malformed final-stat-extra-newline final-stat-missing-newline final-identity-error final-identity-empty final-identity-malformed final-hash-error final-hash-empty final-hash-malformed final-hash-extra-lf final-hash-missing-lf pre-hash-error pre-hash-extra-lf pre-hash-missing-lf cleanup-error cleanup-noop success-no-cleanup success; do
        printf 'serial\n' > "$source/evidence/serial.log"
        printf 'trace\n' > "$source/evidence/replay.log"
        case "$outcome" in
            exit0) replay_rc=0; verify_rc=0;;
            exit2) replay_rc=2; verify_rc=0;;
            exit4) replay_rc=4; verify_rc=0;;
            verifier) replay_rc=3; verify_rc=9;;
            mismatch-serial) replay_rc=3; verify_rc=0; printf 'different serial\n' > "$source/evidence/serial.log";;
            mismatch-trace) replay_rc=3; verify_rc=0; printf 'different trace\n' > "$source/evidence/replay.log";;
            mismatch-both) replay_rc=3; verify_rc=0; printf 'different serial\n' > "$source/evidence/serial.log"; printf 'different trace\n' > "$source/evidence/replay.log";;
            hash-error|hash-full-error|hash-partial-success|hash-duplicate|hash-reordered|hash-malformed|hash-extra|hash-wrong-digest|hash-missing-lf|mktemp-error|mktemp-foreign|mktemp-suffix|mktemp-nonempty|mktemp-symlink|mktemp-hardlink|mktemp-directory|mktemp-fifo|mktemp-missing|mktemp-failed-path|stat-error|stat-error-count|stat-empty-count|stat-multiple-count|stat-malformed-count|stat-extra-newline|stat-missing-newline|identity-malformed|identity-extra-colon|identity-empty-device|identity-extra-newline|identity-missing-newline|mv-error|mv-noop|mv-directory|mv-symlink|mv-hardlink|mv-replacement|mv-mutation|mv-log-mutation|final-stat-error|final-stat-empty|final-stat-malformed|final-stat-extra-newline|final-stat-missing-newline|final-identity-error|final-identity-empty|final-identity-malformed|final-hash-error|final-hash-empty|final-hash-malformed|final-hash-extra-lf|final-hash-missing-lf|pre-hash-error|pre-hash-extra-lf|pre-hash-missing-lf|cleanup-error|cleanup-noop|success-no-cleanup|success) replay_rc=3; verify_rc=0;;
        esac
        printf '%s\n' '#!/bin/sh' "printf 'serial\\n'" "printf 'trace\\n' >&2" "exit $replay_rc" > "$source/replay-fixture.sh"
        printf '%s\n' 'import sys' 'print("SYNTHETIC_VERIFIER_CALLED")' "sys.exit($verify_rc)" > "$source/verify_init_witness.py"
        git -C "$source" add .
        git -C "$source" -c user.name=Fixture -c user.email=fixture@example.invalid commit -q --allow-empty -m "$outcome"
        fixture_pin=$(git -C "$source" rev-parse HEAD)
        sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$fixture_pin/" "$here/reproduce-init.sh" > "$lifecycle/reproduce.sh"
        # Deliberately stale metadata: a normal refresh must change a copy of the index.
        touch -t 200001010000 "$source/replay-fixture.sh"
        cp "$source/.git/index" "$lifecycle/index-before"
        cp "$lifecycle/index-before" "$lifecycle/index-refresh-control"
        GIT_INDEX_FILE="$lifecycle/index-refresh-control" git -C "$source" update-index --refresh
        if cmp -s "$lifecycle/index-before" "$lifecycle/index-refresh-control"; then
            echo 'Replay lifecycle fixture failed to create stale index metadata' >&2
            exit 1
        fi
        cmp "$source/.git/index" "$lifecycle/index-before"
        result=$lifecycle/$outcome
        rc=0
        (
            case "$outcome" in
                hash-error) export PATH="$lifecycle/hash-bin:$PATH";;
                hash-full-error) export FULL_MANIFEST_HASH=1 PATH="$lifecycle/hash-bin:$PATH";;
                hash-partial-success) export PARTIAL_MANIFEST_HASH=1 PATH="$lifecycle/hash-bin:$PATH";;
                hash-duplicate|hash-reordered|hash-malformed|hash-extra|hash-wrong-digest|hash-missing-lf) export INVALID_MANIFEST_HASH="${outcome#hash-}" PATH="$lifecycle/hash-bin:$PATH";;
                mktemp-error) export PATH="$lifecycle/mktemp-bin:$PATH";;
                mktemp-foreign) export FOREIGN_MANIFEST_PATH="$lifecycle/foreign-manifest" PATH="$lifecycle/mktemp-bin:$PATH";;
                mktemp-suffix) export BAD_MANIFEST_SUFFIX=1 PATH="$lifecycle/mktemp-bin:$PATH";;
                mktemp-nonempty|mktemp-symlink|mktemp-hardlink|mktemp-directory|mktemp-fifo|mktemp-missing|mktemp-failed-path) export BAD_MANIFEST_TYPE="${outcome#mktemp-}" FOREIGN_MANIFEST_PATH="$lifecycle/foreign-manifest" EMPTY_MANIFEST_PATH="$lifecycle/empty-manifest" PATH="$lifecycle/mktemp-bin:$PATH";;
                stat-error) export PATH="$lifecycle/stat-bin:$PATH";;
                stat-error-count) export STAT_FALSE_SUCCESS=1 PATH="$lifecycle/stat-bin:$PATH";;
                stat-empty-count) export STAT_INVALID_COUNT='' PATH="$lifecycle/stat-bin:$PATH";;
                stat-multiple-count) export STAT_INVALID_COUNT=2 PATH="$lifecycle/stat-bin:$PATH";;
                stat-extra-newline) export TEMP_LINK_FRAME=extra PATH="$lifecycle/stat-bin:$PATH";;
                stat-missing-newline) export TEMP_LINK_FRAME=missing PATH="$lifecycle/stat-bin:$PATH";;
                stat-malformed-count) export STAT_INVALID_COUNT=1x PATH="$lifecycle/stat-bin:$PATH";;
                identity-malformed) export BAD_IDENTITY=not-an-inode PATH="$lifecycle/stat-bin:$PATH";;
                identity-extra-colon) export BAD_IDENTITY=1:2:3 PATH="$lifecycle/stat-bin:$PATH";;
                identity-empty-device) export BAD_IDENTITY=:2 PATH="$lifecycle/stat-bin:$PATH";;
                identity-extra-newline) export BAD_IDENTITY=1:2 IDENTITY_FRAME=extra PATH="$lifecycle/stat-bin:$PATH";;
                identity-missing-newline) export BAD_IDENTITY=1:2 IDENTITY_FRAME=missing PATH="$lifecycle/stat-bin:$PATH";;
                final-stat-error) export FINAL_STAT_ERROR=1 PATH="$lifecycle/stat-bin:$PATH";;
                final-stat-empty) export FINAL_STAT_INVALID= PATH="$lifecycle/stat-bin:$PATH";;
                final-stat-extra-newline) export FINAL_LINK_FRAME=extra PATH="$lifecycle/stat-bin:$PATH";;
                final-stat-missing-newline) export FINAL_LINK_FRAME=missing PATH="$lifecycle/stat-bin:$PATH";;
                final-stat-malformed) export FINAL_STAT_INVALID=1x PATH="$lifecycle/stat-bin:$PATH";;
                final-identity-error) export FINAL_IDENTITY_ERROR=1 PATH="$lifecycle/stat-bin:$PATH";;
                final-identity-empty) export FINAL_IDENTITY_INVALID= PATH="$lifecycle/stat-bin:$PATH";;
                final-identity-malformed) export FINAL_IDENTITY_INVALID=1:2:3 PATH="$lifecycle/stat-bin:$PATH";;
                final-hash-error|final-hash-empty|final-hash-malformed|final-hash-extra-lf|final-hash-missing-lf) export FINAL_HASH_FAULT="${outcome#final-hash-}" PATH="$lifecycle/hash-bin:$PATH";;
                pre-hash-*) export PRE_HASH_FAULT="${outcome#pre-hash-}" PATH="$lifecycle/hash-bin:$PATH";;
                mv-error) export PATH="$lifecycle/mv-bin:$PATH";;
                mv-noop) export MANIFEST_MV_NOOP=1 PATH="$lifecycle/mv-bin:$PATH";;
                mv-directory|mv-symlink|mv-hardlink|mv-replacement|mv-mutation|mv-log-mutation) export MANIFEST_MV_BAD_TYPE="${outcome#mv-}" PATH="$lifecycle/mv-bin:$PATH";;
                cleanup-error) export CLEANUP_MARKER="$lifecycle/cleanup-marker" PATH="$lifecycle/rm-bin:$PATH";;
                cleanup-noop) export CLEANUP_NOOP=1 CLEANUP_MARKER="$lifecycle/noop-marker" PATH="$lifecycle/rm-bin:$PATH";;
                success-no-cleanup) export MANIFEST_CLEANUP_FORBIDDEN=1 PATH="$lifecycle/rm-bin:$PATH";;
            esac
            sh "$lifecycle/reproduce.sh" "$source" "$guest" "$lifecycle/snapshot" "$result"
        ) > "$lifecycle/stdout" 2> "$lifecycle/stderr" || rc=$?
        cmp "$source/.git/index" "$lifecycle/index-before"
        for temp_manifest in "$result"/.RESULT-SHA256SUMS.*; do
            if [ "$outcome" = mktemp-suffix ] && [ "$temp_manifest" = "$result/.RESULT-SHA256SUMS.abcd-123" ]; then
                require_manifest_file "$temp_manifest"
                [ ! -s "$temp_manifest" ]
                continue
            fi
            if { [ "$outcome" = stat-error ] || [ "$outcome" = stat-error-count ] || [ "$outcome" = stat-empty-count ] || [ "$outcome" = stat-multiple-count ] || [ "$outcome" = stat-malformed-count ] || [ "$outcome" = stat-extra-newline ] || [ "$outcome" = stat-missing-newline ]; } && [ -f "$temp_manifest" ]; then
                require_manifest_file "$temp_manifest"
                [ ! -s "$temp_manifest" ]
                continue
            fi
            case "$outcome:$temp_manifest" in
                mktemp-nonempty:"$result/.RESULT-SHA256SUMS.abcd1234"|mktemp-symlink:"$result/.RESULT-SHA256SUMS.abcd1234"|mktemp-hardlink:"$result/.RESULT-SHA256SUMS.abcd1234"|mktemp-directory:"$result/.RESULT-SHA256SUMS.abcd1234"|mktemp-fifo:"$result/.RESULT-SHA256SUMS.abcd1234"|mktemp-failed-path:"$result/.RESULT-SHA256SUMS.abcd1234") continue;;
            esac
            require_absent "$temp_manifest"
        done
        for leftover in "$source"/.witness-build.*; do
            require_absent "$leftover"
        done
        printf 'serial\n' | cmp - "$result/serial.log"
        if [ "$outcome" = mv-log-mutation ]; then
            printf 'changed replay log\n' | cmp - "$result/replay.log"
        else
            printf 'trace\n' | cmp - "$result/replay.log"
        fi
        [ -z "$(git -C "$source" status --porcelain --untracked-files=all --ignored)" ]
        [ "$(git -C "$source" rev-parse HEAD)" = "$fixture_pin" ]
        # An AND-list alone is not fail-fast under set -e. Reject any final
        # manifest entry on every failed outcome, including dangling links.
        case "$outcome" in
            # The injected mover itself created these foreign final entries.
            # Refuse them without treating them as our owned temporary file.
            success|success-no-cleanup|mv-directory|mv-symlink|mv-hardlink|mv-replacement|mv-mutation|mv-log-mutation|final-stat-error|final-stat-empty|final-stat-malformed|final-stat-extra-newline|final-stat-missing-newline|final-identity-error|final-identity-empty|final-identity-malformed|final-hash-error|final-hash-empty|final-hash-malformed|final-hash-extra-lf|final-hash-missing-lf) ;;
            *) require_absent "$result/RESULT-SHA256SUMS";;
        esac
        case "$outcome" in
            exit*) [ "$rc" -eq 1 ]; require_absent "$result/RESULT-SHA256SUMS"; if grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"; then exit 1; fi;;
            verifier) [ "$rc" -eq 9 ]; require_absent "$result/RESULT-SHA256SUMS"; grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout";;
            mismatch-*) [ "$rc" -eq 1 ]; require_absent "$result/RESULT-SHA256SUMS"; grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout";;
            hash-error|hash-full-error) [ "$rc" -eq 9 ]; require_absent "$result/RESULT-SHA256SUMS"; grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"; grep -Fxq SYNTHETIC_MANIFEST_HASH_FAILURE "$lifecycle/stderr";;
            hash-partial-success|hash-duplicate|hash-reordered|hash-malformed|hash-extra|hash-missing-lf)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq "Result manifest hash output incomplete or invalid" "$lifecycle/stderr";;
            pre-hash-*)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq "Result manifest digest verification failed" "$lifecycle/stderr";;
            hash-wrong-digest)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq "Result manifest digest verification failed" "$lifecycle/stderr";;
            cleanup-error)
                [ "$rc" -eq 9 ]
                [ -f "$lifecycle/cleanup-marker" ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq SYNTHETIC_BUILD_CLEANUP_FAILURE "$lifecycle/stderr";;
            cleanup-noop)
                [ "$rc" -eq 1 ]
                [ -f "$lifecycle/noop-marker" ]
                grep -Fxq SYNTHETIC_BUILD_CLEANUP_NOOP "$lifecycle/stderr"
                grep -Fxq 'Replay build cleanup did not remove its path' "$lifecycle/stderr"
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout";;
            mktemp-foreign)
                [ "$rc" -eq 1 ]
                cmp "$lifecycle/foreign-before" "$lifecycle/foreign-manifest"
                grep -Fxq 'Result manifest allocator returned an invalid path' "$lifecycle/stderr";;
            mktemp-suffix)
                [ "$rc" -eq 1 ]
                require_manifest_file "$result/.RESULT-SHA256SUMS.abcd-123"
                [ ! -s "$result/.RESULT-SHA256SUMS.abcd-123" ]
                grep -Fxq 'Result manifest allocator returned an invalid path' "$lifecycle/stderr";;
            stat-error|stat-error-count|stat-empty-count|stat-multiple-count|stat-malformed-count|stat-extra-newline|stat-missing-newline)
                [ "$rc" -eq 1 ]
                case "$outcome" in
                    stat-error|stat-error-count) grep -Fxq SYNTHETIC_MANIFEST_STAT_FAILURE "$lifecycle/stderr";;
                    *) if grep -Fq SYNTHETIC_MANIFEST_STAT_FAILURE "$lifecycle/stderr"; then exit 1; fi;;
                esac
                grep -Fxq 'Result manifest allocator did not return a singly linked file' "$lifecycle/stderr"
                set -- "$result"/.RESULT-SHA256SUMS.*
                [ "$#" -eq 1 ]
                require_manifest_file "$1"
                [ ! -s "$1" ];;
            mktemp-missing)
                [ "$rc" -eq 1 ]
                require_absent "$result/.RESULT-SHA256SUMS.abcd1234"
                grep -Fxq 'Result manifest allocator did not return an empty regular file' "$lifecycle/stderr";;
            mktemp-failed-path)
                [ "$rc" -eq 9 ]
                require_manifest_file "$result/.RESULT-SHA256SUMS.abcd1234"
                printf 'foreign bytes\n' | cmp - "$result/.RESULT-SHA256SUMS.abcd1234"
                grep -Fxq SYNTHETIC_MANIFEST_MKTEMP_FAILURE "$lifecycle/stderr";;
            mktemp-nonempty|mktemp-symlink|mktemp-hardlink|mktemp-directory|mktemp-fifo)
                [ "$rc" -eq 1 ]
                cmp "$lifecycle/foreign-before" "$lifecycle/foreign-manifest"
                [ ! -s "$lifecycle/empty-manifest" ]
                case "$outcome" in
                    mktemp-nonempty) printf 'foreign bytes\n' | cmp - "$result/.RESULT-SHA256SUMS.abcd1234"; grep -Fxq 'Result manifest allocator did not return an empty regular file' "$lifecycle/stderr";;
                    mktemp-symlink) [ "$(readlink "$result/.RESULT-SHA256SUMS.abcd1234")" = "$lifecycle/foreign-manifest" ]; grep -Fxq 'Result manifest allocator did not return an empty regular file' "$lifecycle/stderr";;
                    mktemp-hardlink) [ "$result/.RESULT-SHA256SUMS.abcd1234" -ef "$lifecycle/empty-manifest" ]; [ "$(stat -c %h "$lifecycle/empty-manifest")" = 2 ]; grep -Fxq 'Result manifest allocator did not return a singly linked file' "$lifecycle/stderr";;
                    mktemp-directory) [ -d "$result/.RESULT-SHA256SUMS.abcd1234" ]; [ ! -L "$result/.RESULT-SHA256SUMS.abcd1234" ]; grep -Fxq 'Result manifest allocator did not return an empty regular file' "$lifecycle/stderr";;
                    mktemp-fifo) [ -p "$result/.RESULT-SHA256SUMS.abcd1234" ]; [ ! -L "$result/.RESULT-SHA256SUMS.abcd1234" ]; grep -Fxq 'Result manifest allocator did not return an empty regular file' "$lifecycle/stderr";;
                esac;;
            identity-*)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq 'Result manifest identity unavailable' "$lifecycle/stderr";;
            final-stat-error|final-stat-empty|final-stat-malformed|final-stat-extra-newline|final-stat-missing-newline|final-identity-error|final-identity-empty|final-identity-malformed|final-hash-error|final-hash-empty|final-hash-malformed|final-hash-extra-lf|final-hash-missing-lf)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq 'Result manifest publication did not complete' "$lifecycle/stderr"
                (cd "$result"; require_manifest_file RESULT-SHA256SUMS; sha256sum build.log serial.log replay.log | cmp - RESULT-SHA256SUMS);;
            mv-noop)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq "Result manifest publication did not complete" "$lifecycle/stderr";;
            mv-log-mutation)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq 'Result manifest publication did not complete' "$lifecycle/stderr"
                (cd "$result"; require_manifest_file RESULT-SHA256SUMS; if sha256sum --check --strict RESULT-SHA256SUMS >/dev/null 2>&1; then exit 1; fi);;
            mv-directory|mv-symlink|mv-hardlink|mv-replacement|mv-mutation)
                [ "$rc" -eq 1 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                grep -Fxq 'Result manifest publication did not complete' "$lifecycle/stderr"
                case "$outcome" in
                    mv-directory)
                        [ -d "$result/RESULT-SHA256SUMS" ] && [ ! -L "$result/RESULT-SHA256SUMS" ]
                        saved=RESULT-SHA256SUMS/saved-manifest;;
                    mv-symlink)
                        [ -L "$result/RESULT-SHA256SUMS" ]
                        [ "$(readlink "$result/RESULT-SHA256SUMS")" = saved-manifest ]
                        saved=saved-manifest;;
                    mv-hardlink)
                        [ "$result/RESULT-SHA256SUMS" -ef "$result/saved-manifest" ]
                        [ "$(stat -c %h -- "$result/saved-manifest")" = 2 ]
                        saved=saved-manifest;;
                    mv-replacement)
                        [ ! "$result/RESULT-SHA256SUMS" -ef "$result/saved-manifest" ]
                        printf "foreign replacement\n" | cmp - "$result/RESULT-SHA256SUMS"
                        saved=saved-manifest;;
                    mv-mutation)
                        require_manifest_file "$result/RESULT-SHA256SUMS"
                        printf "foreign mutation\n" | cmp - "$result/RESULT-SHA256SUMS"
                        saved=saved-manifest;;
                esac
                (cd "$result"; require_manifest_file "$saved"; sha256sum build.log serial.log replay.log | cmp - "$saved");;
            mktemp-error|mv-error)
                [ "$rc" -eq 9 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                case "$outcome" in
                    mktemp-error) grep -Fxq SYNTHETIC_MANIFEST_MKTEMP_FAILURE "$lifecycle/stderr";;
                    mv-error) grep -Fxq SYNTHETIC_MANIFEST_MV_FAILURE "$lifecycle/stderr";;
                esac;;
            success|success-no-cleanup) [ "$rc" -eq 0 ]; grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"; (cd "$result"; require_manifest_file RESULT-SHA256SUMS; sha256sum -c RESULT-SHA256SUMS; sha256sum build.log serial.log replay.log | cmp - RESULT-SHA256SUMS);;
        esac
    done
)
printf 'PASS: 64 rejected synthetic replays and two successful controls\n'

# An ignored build error could otherwise be followed by a runnable replay and
# matching evidence. Inherited ignore-errors, touch, question or dry-run modes must not publish success.
(
    lifecycle=$work/ignored-build-error
    source=$lifecycle/source
    guest=$lifecycle/inputs
    mkdir -p "$source/evidence" "$guest"
    printf 'kernel\n' > "$guest/bzImage"
    printf 'initramfs\n' > "$guest/initramfs.gz"
    printf 'checkpoint\n' > "$lifecycle/snapshot"
    (cd "$guest"; sha256sum bzImage initramfs.gz) > "$source/evidence/INPUT-SHA256SUMS"
    sha256sum "$lifecycle/snapshot" > "$source/evidence/CHECKPOINT-SHA256SUMS"
    printf 'serial\n' > "$source/evidence/serial.log"
    printf 'trace\n' > "$source/evidence/replay.log"
    printf '%s\n' '#!/bin/sh' "printf 'serial\\n'" "printf 'trace\\n' >&2" 'exit 3' > "$source/replay-fixture.sh"
    printf '%s\n' 'print("SYNTHETIC_VERIFIER_CALLED")' > "$source/verify_init_witness.py"
    printf '%s\n\t%s\n\t%s\n\t%s\n\t%s\n' '$(BUILD_DIR)/linux-replay:' '@echo SYNTHETIC_BUILD_FAILURE' '@false' '@cp replay-fixture.sh "$@"' '@chmod +x "$@"' > "$source/Makefile"
    git -C "$source" init -q
    printf '%s\n' '.IGNORE:' '$(info SYNTHETIC_FOREIGN_MAKEFILE)' > "$lifecycle/foreign.mk"
    printf '%s\n' '$(error SYNTHETIC_ABORT)' > "$lifecycle/abort.mk"
    for outcome in baseline makeflags gnumakeflags both touch-makeflags touch-gnumakeflags question-makeflags question-gnumakeflags dry-run-makeflags dry-run-gnumakeflags foreign-makefile eval-makeflags eval-gnumakeflags recovery recovery-shell-makeflags recovery-shell-gnumakeflags recovery-abort-makeflags recovery-abort-gnumakeflags recovery-abort-makefiles; do
        if [ "$outcome" = recovery ]; then
            sed -i '/@false$/d' "$source/Makefile"
        fi
        git -C "$source" add .
        git -C "$source" -c user.name=Fixture -c user.email=fixture@example.invalid commit -q --allow-empty -m "$outcome"
        fixture_pin=$(git -C "$source" rev-parse HEAD)
        sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$fixture_pin/" "$here/reproduce-init.sh" > "$lifecycle/reproduce.sh"
        result=$lifecycle/$outcome
        # Refresh a known different timestamp first: successive build outcomes
        # can use the same unchanged tracked script.
        touch -t 200101010000 "$source/replay-fixture.sh"
        git -C "$source" update-index --refresh
        touch -t 200001010000 "$source/replay-fixture.sh"
        cp "$source/.git/index" "$lifecycle/build-index-before"
        cp "$lifecycle/build-index-before" "$lifecycle/build-index-refresh-control"
        GIT_INDEX_FILE="$lifecycle/build-index-refresh-control" git -C "$source" update-index --refresh
        if cmp -s "$lifecycle/build-index-before" "$lifecycle/build-index-refresh-control"; then
            echo 'Build lifecycle fixture failed to create stale index metadata' >&2
            exit 1
        fi
        cmp "$source/.git/index" "$lifecycle/build-index-before"
        rc=0
        (
            case "$outcome" in
                makeflags|recovery) export MAKEFLAGS=-i;;
                gnumakeflags) export GNUMAKEFLAGS=--ignore-errors;;
                both) export MAKEFLAGS=--ignore-errors GNUMAKEFLAGS=-i;;
                touch-makeflags) export MAKEFLAGS=-t;;
                touch-gnumakeflags) export GNUMAKEFLAGS=--touch;;
                question-makeflags) export MAKEFLAGS=-q;;
                question-gnumakeflags) export GNUMAKEFLAGS=--question;;
                dry-run-makeflags) export MAKEFLAGS=-n;;
                dry-run-gnumakeflags) export GNUMAKEFLAGS=--just-print;;
                foreign-makefile) export MAKEFILES="$lifecycle/foreign.mk";;
                eval-makeflags) export MAKEFLAGS='--eval=.IGNORE:';;
                eval-gnumakeflags) export GNUMAKEFLAGS='--eval=.IGNORE:';;
                recovery-shell-makeflags) export MAKEFLAGS='SHELL=/bin/false';;
                recovery-shell-gnumakeflags) export GNUMAKEFLAGS='SHELL=/bin/false';;
                recovery-abort-makeflags) export MAKEFLAGS='--eval=$$(error\ SYNTHETIC_ABORT)';;
                recovery-abort-gnumakeflags) export GNUMAKEFLAGS='--eval=$$(error\ SYNTHETIC_ABORT)';;
                recovery-abort-makefiles) export MAKEFILES="$lifecycle/abort.mk";;
            esac
            sh "$lifecycle/reproduce.sh" "$source" "$guest" "$lifecycle/snapshot" "$result"
        ) > "$lifecycle/stdout" 2> "$lifecycle/stderr" || rc=$?
        cmp "$source/.git/index" "$lifecycle/build-index-before"
        for leftover in "$source"/.witness-build.*; do
            require_absent "$leftover"
        done
        grep -Fxq SYNTHETIC_BUILD_FAILURE "$result/build.log"
        if grep -Fxq SYNTHETIC_FOREIGN_MAKEFILE "$result/build.log"; then exit 1; fi
        if grep -q SYNTHETIC_ABORT "$result/build.log"; then exit 1; fi
        [ -z "$(git -C "$source" status --porcelain --untracked-files=all --ignored)" ]
        [ "$(git -C "$source" rev-parse HEAD)" = "$fixture_pin" ]
        case "$outcome" in
        recovery*)
            [ "$rc" -eq 0 ]
            grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
            (cd "$result"; require_manifest_file RESULT-SHA256SUMS; sha256sum -c RESULT-SHA256SUMS; sha256sum build.log serial.log replay.log | cmp - RESULT-SHA256SUMS);;
        *)
            [ "$rc" -eq 2 ]
            require_absent "$result/serial.log"
            require_absent "$result/replay.log"
            require_absent "$result/RESULT-SHA256SUMS"
            if grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"; then exit 1; fi;;
        esac
    done

    # Make may succeed without producing a runnable artifact. Neither a missing
    # binary, non-executable file, directory, dangling link or missing interpreter constitutes replay evidence.
    chmod +x "$source/replay-fixture.sh"
    # A regular, singly linked executable through an aliased build directory
    # is still not a fresh artifact.
    mkdir "$source/replay-alias"
    cp "$source/replay-fixture.sh" "$source/replay-alias/linux-replay"
    # A stat failure must not be trusted even when stdout contains the expected count.
    mkdir "$lifecycle/stat-bin"
    printf '%s\n' '#!/bin/sh' 'case "${ARTIFACT_LINK_FRAME-}" in missing) printf 1;; extra) printf "1\n\n";; *) printf "%s\n" "${ARTIFACT_LINK_COUNT-1}";; esac' 'exit "${ARTIFACT_STAT_RC-9}"' > "$lifecycle/stat-bin/stat"
    chmod +x "$lifecycle/stat-bin/stat"
    for artifact in missing nonexec directory fifo missing-interpreter dangling linked-executable hardlinked-executable empty-executable stat-error stat-empty stat-multiple stat-malformed stat-extra-lf stat-missing-lf directory-alias recovery; do
        printf '%s\n\t%s\n' '$(BUILD_DIR)/linux-replay:' '@echo SYNTHETIC_ARTIFACT_BUILD' > "$source/Makefile"
        case "$artifact" in
            nonexec|stat-error|stat-empty|stat-multiple|stat-malformed|stat-extra-lf|stat-missing-lf|recovery) printf '\t%s\n' '@cp replay-fixture.sh "$@"' '@chmod 0644 "$@"' >> "$source/Makefile";;
            directory) printf '\t%s\n' '@mkdir "$@"' >> "$source/Makefile";;
            fifo) printf '\t%s\n' '@mkfifo "$@"' '@chmod +x "$@"' >> "$source/Makefile";;
            empty-executable) printf '\t%s\n' '@touch "$@"' '@chmod +x "$@"' >> "$source/Makefile";;
            missing-interpreter) printf '\t%s\n' '@printf "#!/nonexistent-skrillex-fixture-interpreter\n" > "$@"' '@chmod +x "$@"' >> "$source/Makefile";;
            dangling) printf '\t%s\n' '@ln -s nonexistent-replay-target "$@"' >> "$source/Makefile";;
            linked-executable) printf '\t%s\n' '@ln -s ../replay-fixture.sh "$@"' >> "$source/Makefile";;
            hardlinked-executable) printf '\t%s\n' '@ln replay-fixture.sh "$@"' >> "$source/Makefile";;
            directory-alias) printf '\t%s\n' '@rmdir "$(BUILD_DIR)"' '@ln -s replay-alias "$(BUILD_DIR)"' >> "$source/Makefile";;
        esac
        case "$artifact" in recovery|stat-*) printf '\t%s\n' '@chmod +x "$@"' >> "$source/Makefile";; esac
        git -C "$source" add .
        git -C "$source" -c user.name=Fixture -c user.email=fixture@example.invalid commit -q --allow-empty -m "artifact-$artifact"
        fixture_pin=$(git -C "$source" rev-parse HEAD)
        sed "s/aa5d3d7818b006df47593e1ffb6346739e8af259/$fixture_pin/" "$here/reproduce-init.sh" > "$lifecycle/reproduce.sh"
        result=$lifecycle/artifact-$artifact
        # Ensure stale stat metadata is observable even if the tracked replay
        # script is unchanged across artifact outcomes.
        touch -t 200101010000 "$source/replay-fixture.sh"
        git -C "$source" update-index --refresh
        touch -t 200001010000 "$source/replay-fixture.sh"
        cp "$source/.git/index" "$lifecycle/artifact-index-before"
        cp "$lifecycle/artifact-index-before" "$lifecycle/artifact-index-refresh-control"
        GIT_INDEX_FILE="$lifecycle/artifact-index-refresh-control" git -C "$source" update-index --refresh
        if cmp -s "$lifecycle/artifact-index-before" "$lifecycle/artifact-index-refresh-control"; then
            echo 'Artifact lifecycle fixture failed to create stale index metadata' >&2
            exit 1
        fi
        cmp "$source/.git/index" "$lifecycle/artifact-index-before"
        rc=0
        (
            case "$artifact" in
                stat-error) export PATH="$lifecycle/stat-bin:$PATH";;
                stat-empty) export ARTIFACT_LINK_COUNT='' ARTIFACT_STAT_RC=0 PATH="$lifecycle/stat-bin:$PATH";;
                stat-multiple) export ARTIFACT_LINK_COUNT=2 ARTIFACT_STAT_RC=0 PATH="$lifecycle/stat-bin:$PATH";;
                stat-malformed) export ARTIFACT_LINK_COUNT=1x ARTIFACT_STAT_RC=0 PATH="$lifecycle/stat-bin:$PATH";;
                stat-extra-lf) export ARTIFACT_LINK_FRAME=extra ARTIFACT_STAT_RC=0 PATH="$lifecycle/stat-bin:$PATH";;
                stat-missing-lf) export ARTIFACT_LINK_FRAME=missing ARTIFACT_STAT_RC=0 PATH="$lifecycle/stat-bin:$PATH";;
            esac
            sh "$lifecycle/reproduce.sh" "$source" "$guest" "$lifecycle/snapshot" "$result"
        ) > "$lifecycle/stdout" 2> "$lifecycle/stderr" || rc=$?
        cmp "$source/.git/index" "$lifecycle/artifact-index-before"
        grep -Fxq SYNTHETIC_ARTIFACT_BUILD "$result/build.log"
        # Git status does not detect an empty leaked build directory.
        for leftover in "$source"/.witness-build.*; do
            [ ! -e "$leftover" ] && [ ! -L "$leftover" ] || exit 1
        done
        [ -z "$(git -C "$source" status --porcelain --untracked-files=all --ignored)" ]
        [ "$(git -C "$source" rev-parse HEAD)" = "$fixture_pin" ]
        case "$artifact" in
            recovery)
                [ "$rc" -eq 0 ]
                grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"
                (cd "$result"; require_manifest_file RESULT-SHA256SUMS; sha256sum -c RESULT-SHA256SUMS; sha256sum build.log serial.log replay.log | cmp - RESULT-SHA256SUMS);;
            *)
                [ "$rc" -eq 1 ]
                [ -f "$result/serial.log" ]
                [ ! -s "$result/serial.log" ]
                [ -s "$result/replay.log" ]
                case "$artifact" in
                    missing|nonexec|directory|fifo|empty-executable)
                        grep -Fxq 'Replay build artifact must be a nonempty executable regular file' "$result/replay.log";;
                esac
                if [ "$artifact" = directory-alias ]; then
                    grep -Fxq 'Replay build directory must be a real directory' "$result/replay.log"
                    cmp "$source/replay-fixture.sh" "$source/replay-alias/linux-replay"
                    [ "$(stat -c %h -- "$source/replay-alias/linux-replay")" = 1 ]
                fi
                if [ "$artifact" = linked-executable ]; then
                    grep -Fxq 'Replay build artifact must not be a symbolic link' "$result/replay.log"
                fi
                case "$artifact" in hardlinked-executable|stat-*)
                    grep -Fxq 'Replay build artifact must have exactly one hard link' "$result/replay.log"
                    [ "$(stat -c %h -- "$source/replay-fixture.sh")" = 1 ];;
                esac
                require_absent "$result/RESULT-SHA256SUMS"
                if grep -Fxq SYNTHETIC_VERIFIER_CALLED "$lifecycle/stdout"; then exit 1; fi;;
        esac
    done
)
printf 'PASS: thirteen build-error refusals, sixteen unusable artifact refusals and seven successful synthetic controls\n'
