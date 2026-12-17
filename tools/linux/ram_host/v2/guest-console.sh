#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
. /p0/guest-state.sh
if [ ! -f "$D/serial.log" ]; then
    printf '[HOST ARM64] No v2 guest sample log; no launch performed.\n' >&2
    exit 2
fi
if ! p0_guest_live; then
    "$B" cat "$D/serial.log"
    printf '\n[HOST ARM64] Guest is not live; saved stdout only, input refused.\n' >&2
    if [ -f "$D/raw-status" ]; then
        printf '[HOST ARM64] Raw status: %s\n' "$("$B" cat "$D/raw-status")" >&2
    fi
    exit 3
fi
[ -t 0 ] || { printf '[HOST ARM64] Interactive terminal required; input refused.\n' >&2; exit 2; }
"$B" mkdir "$D/console-lock" 2>/dev/null || {
    printf '[HOST ARM64] A console is already attached; input refused.\n' >&2; exit 2;
}
p0_saved_tty=
p0_follower=
p0_follower_started=
p0_cleanup() {
    trap '' HUP INT TERM USR1
    if [ -n "$p0_follower" ]; then
        p0_now=$(p0_proc_start "$p0_follower") || p0_now=
        if [ -n "$p0_follower_started" ] && [ "$p0_now" = "$p0_follower_started" ]; then
            "$B" kill "$p0_follower" 2>/dev/null
        fi
        wait "$p0_follower" 2>/dev/null
    fi
    if [ -n "$p0_saved_tty" ]; then
        # A partial line or pasted lines intended for the guest must not become
        # host-shell commands after exit. Drain without interpreting/replaying
        # them; MIN=0/TIME=0 ends an empty read, with a timeout for ongoing input.
        if "$B" timeout -s TERM -k 1 1 "$B" stty -echo -icanon min 0 time 0; then
            "$B" timeout -s TERM -k 1 1 "$B" dd bs=4096 >/dev/null 2>&1
        fi
        # Always attempt restoration, even if terminal setup/drain failed.
        "$B" stty "$p0_saved_tty"
    fi
    "$B" rmdir "$D/console-lock" 2>/dev/null
}
p0_ended() {
    # Exit can precede atomic publication of the parent's final receipt.
    p0_wait=0
    while [ ! -f "$D/raw-status" ] && [ "$p0_wait" -lt 10 ]; do
        "$B" sleep 0.1; p0_wait=$((p0_wait + 1))
    done
    if [ -f "$D/raw-status" ]; then
        printf '\n[HOST ARM64] Guest ended, raw status %s.\n' "$("$B" cat "$D/raw-status")" >&2
    else
        printf '\n[HOST ARM64] Guest is not live; final raw status pending.\n' >&2
    fi
    printf '[HOST ARM64] Limits: 600 s TERM + 5 s kill, 3.2B instructions, 440000 calls.\n' >&2
    printf '[HOST ARM64] Returning to HOST-ARM64; no guest-shell success inferred.\n' >&2
    exit 0
}
trap p0_cleanup EXIT
trap 'exit 130' INT
trap 'exit 129' HUP
trap 'exit 143' TERM
trap p0_ended USR1
p0_saved_tty=$("$B" stty -g) || exit 2
"$B" stty -echo || exit 2
p0_console_started=$(p0_proc_start "$$") || exit 2
printf '[HOST ARM64] Guest stdout follows; local input echo is OFF.\n' >&2
printf '[HOST ARM64] Type ~. alone, or EOF, to return. Guest keeps its existing bounds.\n' >&2
printf '[HOST ARM64] Queued guest input is discarded when this console closes.\n' >&2
printf '[HOST ARM64] Input delivery is not a guest response or shell proof.\n' >&2
"$B" sh /p0/guest-follow.sh "$$" "$p0_console_started" &
p0_follower=$!
p0_follower_started=$(p0_proc_start "$p0_follower") || p0_follower_started=
while IFS= read -r p0_line; do
    if [ "$p0_line" = '~.' ]; then break; fi
    if [ "${#p0_line}" -gt 512 ]; then
        printf '[HOST ARM64] Input exceeds 512 bytes; not sent.\n' >&2
        continue
    fi
    if ! p0_guest_live; then p0_ended; fi
    printf '%s\n' "$p0_line" | "$B" timeout -s TERM -k 1 2 "$B" sh /p0/guest-send.sh
    p0_send_rc=$?
    if [ "$p0_send_rc" -ne 0 ]; then
        printf '[HOST ARM64] Input not confirmed; bounded sender raw status %s.\n' "$p0_send_rc" >&2
        if ! p0_guest_live; then p0_ended; fi
    fi
done
printf '\n[HOST ARM64] Console detached; returning to HOST-ARM64. No guest restart or kill.\n' >&2
exit 0
