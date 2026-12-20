#!/bin/sh
# SKRCOW01 local aggregate reader. Use BusyBox ash and trusted, immutable regular files.
# Modes: prefix (exact standalone metadata), empty_fixture (known fresh test object only).
set +x
exec 2>/dev/null
set -eu
set -o pipefail
export LC_ALL=C
die() { printf '%s\n' '{"error":"metadata rejected"}'; exit 1; }
bb() {
    if [ -n "${BB_LOADER:-}" ]; then
        "$BB_LOADER" "${BB_EXE:?}" "$@"
    else
        "${BB_EXE:-busybox}" "$@"
    fi
}
[ "$#" -eq 2 ] || die
mode=$1
src=$2
case "$src" in -*) die ;; esac
stamp() {
    [ -f "$src" ] && [ ! -L "$src" ] && bb stat -c '%s %d:%i:%Y:%Z' "$src"
}
before=$(stamp) || die
case "$mode:${before%% *}" in
    prefix:405504) ;;
    empty_fixture:134164480) [ "${src##*/}" = new-stock.cow ] || die ;;
    *) die ;;
esac
# Every read ends before the first payload byte. count_bytes prevents a rounded-up tail.
range() {
    [ "$1" -ge 0 ] && [ "$2" -gt 0 ] && [ "$(($1 + $2))" -le 405504 ] || return 1
    bb dd if="$src" bs=4096 iflag=skip_bytes,count_bytes,fullblock skip="$1" count="$2"
}
digest() {
    sum=$(range "$1" "$2" | bb sha256sum) || return 1
    printf '%s' "${sum%% *}"
}
header=$(digest 0 192) || die
[ "$header" = a08b8c354afa814c5cad2ec267e3f657ef74a4c5db6d2ab65e06a2921c5665b0 ] || die
initial=$(digest 0 405504) || die
if [ "$mode" = empty_fixture ]; then
    [ "$initial" = efc1b3e624cbe234023eba5b46ea04a997d02a5fd76cd290f00a86dfcb5ebac4 ] || die
fi
# Digest each map with its hash field replaced by 32 binary zeros.
map_ok() {
    want=$(range "$(($1+32))" 32 | bb od -A n -v -t x1 | bb tr -d ' \n') || return 1
    [ "${#want}" -eq 64 ] || return 1
    got=$({
        range "$1" 32 || exit 1
        for word in 1 2 3 4; do
            printf '\000\000\000\000\000\000\000\000' || exit 1
        done
        range "$(($1+64))" 200640 || exit 1
    } | bb sha256sum) || return 1
    if [ "${got%% *}" = "$want" ]; then printf 1; else printf 0; fi
}
a=$(map_ok 192) || die
b=$(map_ok 200896) || die

# od produces 16 unsigned words per 64-byte row. Abort on wrong endianness or short input.
printf '\001\000\000\000' | bb od -A n -v -t u4 | bb awk 'END { exit !(NR==1 && NF==1 && $1==1) }' || die
result=$(range 0 405504 | bb od -A n -v -t u4 -w64 | bb awk -v a="$a" -v b="$b" '
function decimal64(hi, lo, x, s) {
    # Never round a uint64 generation through a single floating-point value.
    do {
        x = (hi % 10)*4294967296 + lo
        s = sprintf("%d",x % 10) s
        hi = int(hi/10)
        lo = int(x/10)
    } while (hi || lo)
    return s
}
BEGIN { ok[0]=a+0; ok[1]=b+0 }
NF != 16 { failed=1; exit }
NR <= 3 { next }
{
    # Each valid copy has one header, 3072 entry rows and 63 zero padding rows.
    idx = (NR>=3140)
    row = NR - (idx ? 3140 : 4)
    if (NR>=6276) {
        if ($0 ~ /[1-9]/) { failed=1; exit }
        next
    }
    if (!ok[idx]) next
    if (row==0) {
        hi[idx]=$4+0; lo[idx]=$3+0; used[idx]=$5+0
        if ($1!=1297238867 || $2!=825249857 || (!$3 && !$4) ||
            $6!=0 || $5>2041 || $7!=49152 || $8!=0) ok[idx]=0
        next
    }
    if ($0 !~ /[1-9]/) next
    if (row>3072) { ok[idx]=0; next }
    for (i=1; i<=16; ++i) {
        v=$i+0
        if (!v) continue
        if (v>used[idx] || ((idx,v) in seen)) { ok[idx]=0; break }
        seen[idx,v]=(row-1)*16+i
        found[idx]++
    }
}
END {
    if (failed || NR!=6336) exit 1
    consistent=1
    for (k=0; k<=1; ++k) {
        if (found[k]+0!=used[k]+0) ok[k]=0
        if (ok[k] && (hi[k]!=0 || (lo[k]==1 ? used[k]!=0 : lo[k]>used[k]+1))) consistent=0
    }
    n=ok[0]+ok[1]
    if (n<1) exit 1
    winner=ok[1] ? 1 : 0
    if (n==2) {
        if (hi[0]>hi[1] || (hi[0]==hi[1] && lo[0]>=lo[1])) winner=0
        old=1-winner
        same=(hi[0]==hi[1] && lo[0]==lo[1])
        if (same && used[0]!=used[1]) exit 1
        if (!same && (used[old]>=used[winner] || lo[old]+1!=lo[winner])) consistent=0
        for (v=1; v<=used[old]; ++v) {
            if (seen[old,v]!=seen[winner,v]) {
                if (same) exit 1
                consistent=0
                break
            }
        }
    }
    gen=decimal64(hi[winner],lo[winner])
    bound=consistent ? sprintf("%d",used[winner]) : "null"
    printf "{\"mode\":\"validated_metadata\",\"slot_capacity\":2041,\"slot_bytes\":65536,"
    printf "\"selected_generation\":%s,\"saved_slots\":%d,\"valid_copies\":%d,",gen,used[winner],n
    printf "\"saved_slot_bytes\":%d,\"saved_slot_pct\":%.5f,",used[winner]*65536,100*used[winner]/2041
    printf "\"lower_bound_if_continuous_writer\":%s}\n",bound
}') || die
[ -n "$result" ] || die
again=$(digest 0 405504) || die
after=$(stamp) || die
[ "$initial" = "$again" ] && [ "$before" = "$after" ] || die
printf '%s\n' "$result"
