#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
. /p0/guest-state.sh
p0_console_pid=$1
p0_console_started=$2
p0_offset=0
# Capture liveness before reading size. Once no child is live, a final
# snapshot drains its last stdout before waking the blocked console read.
while :; do
    p0_alive=0
    if p0_guest_live; then p0_alive=1; fi
    p0_size=$("$B" wc -c < "$D/serial.log") || break
    case "$p0_size" in ''|*[!0-9]*) break ;; esac
    [ "$p0_size" -ge "$p0_offset" ] || break
    p0_count=$((p0_size - p0_offset))
    if [ "$p0_count" -gt 0 ]; then
        "$B" dd if="$D/serial.log" bs=1 skip="$p0_offset" count="$p0_count" 2>/dev/null || break
        p0_offset=$p0_size
    fi
    [ "$p0_alive" -eq 1 ] || break
    "$B" sleep 0.1
done
p0_now=$(p0_proc_start "$p0_console_pid") || exit 0
if [ "$p0_now" = "$p0_console_started" ]; then
    "$B" kill -USR1 "$p0_console_pid" 2>/dev/null
fi
exit 0
