#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
. /p0/guest-state.sh
umask 077
P0_LAYOUT=@GUEST_LAYOUT@
case "$P0_LAYOUT" in
    legacy128) p0_mib=128 ;;
    profile16) p0_mib=1536 ;;
    *) printf 'P0 v2: invalid packaged layout; not run.\n' >&2; exit 2 ;;
esac
# Exclusive once-per-boot directory: no reuse of queued input or old receipts.
"$B" mkdir "$D" || { printf 'P0 v2: existing sample refused; no restart.\n' >&2; exit 2; }
"$B" mkfifo "$D/input" || exit 2
# Only this parent keeps FIFO O_RDWR fd 8; the guest closes that keeper.
exec 8<>"$D/input" || exit 2
p0_cmdline='console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable'
set -- "$B" timeout -s TERM -k 5 600 /p0/ld16-fixed-replay \
    /guest/bzImage /guest/initramfs.gz "$p0_mib" 3200000000 native
if [ "$P0_LAYOUT" = profile16 ]; then set -- "$@" --profile16; fi
set -- "$@" --max-calls=440000 --progress=4000000 --serial-stdin "--cmdline=$p0_cmdline"
{ for p0_arg do printf "'%s' " "$p0_arg"; done; printf '\n'; } > "$D/command.txt" || exit 2
"$B" cat /proc/uptime > "$D/start" || exit 2
printf 'RUNNING_ONCE\n' > /run/p0/sample-status.txt
"$@" < "$D/input" 8>&- > "$D/serial.log" 2> "$D/runner.log" &
p0_runner_pid=$!
printf '%s\n' "$p0_runner_pid" > "$D/runner-pid"
# BusyBox timeout execs the supplied program, retaining this PID/starttime.
# An immediate child exit may leave no live state; wait still records its code.
if p0_started=$(p0_proc_start "$p0_runner_pid"); then
    printf '%s %s\n' "$p0_runner_pid" "$p0_started" > "$D/runner-state.tmp" &&
        "$B" mv "$D/runner-state.tmp" "$D/runner-state"
fi
wait "$p0_runner_pid"
p0_rc=$?
exec 8>&-
"$B" cat /proc/uptime > "$D/end"
printf '%s\n' "$p0_rc" > "$D/raw-status.tmp" && "$B" mv "$D/raw-status.tmp" "$D/raw-status"
printf 'EXITED_RAW_STATUS_%s\n' "$p0_rc" > /run/p0/sample-status.txt
printf 'P0 v2: guest process ended, raw status %s; no shell-success verdict.\n' "$p0_rc"
exit 0
