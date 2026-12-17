#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Host /proc identities do not prove guest /init or accepted guest input.
B=/p0/busybox
D=/run/p0/guest-v2

p0_proc_start() (
    case "$1" in ''|*[!0-9]*) exit 1 ;; esac
    [ "$1" -gt 1 ] || exit 1
    p0_stat=$("$B" cat "/proc/$1/stat" 2>/dev/null) || exit 1
    # comm can contain spaces/parentheses; field 22 is the twentieth word
    # following its final ') '. Reject zombie/dead identities.
    p0_rest=${p0_stat##*) }
    [ "$p0_rest" != "$p0_stat" ] || exit 1
    set -f
    set -- $p0_rest
    [ "$#" -ge 20 ] || exit 1
    case "$1" in Z|X|x) exit 1 ;; esac
    shift 19
    case "$1" in ''|*[!0-9]*) exit 1 ;; esac
    printf '%s\n' "$1"
)

p0_guest_live() (
    [ ! -e "$D/raw-status" ] && [ -p "$D/input" ] && [ -f "$D/runner-state" ] || exit 1
    IFS=' ' read -r p0_pid p0_started p0_extra < "$D/runner-state" || exit 1
    [ -z "$p0_extra" ] || exit 1
    case "$p0_started" in ''|*[!0-9]*) exit 1 ;; esac
    p0_now=$(p0_proc_start "$p0_pid") || exit 1
    [ "$p0_now" = "$p0_started" ]
)
