#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
B=/p0/busybox
printf 'RUNNING_ONCE\n' > /run/p0/sample-status.txt
"$B" cat /proc/uptime > /run/p0/sample-start-uptime.txt
printf '%s\n' 'timeout -s TERM -k 5 30 /p0/ld16-fixed-replay /guest/bzImage /guest/initramfs.gz 1536 32768 native --profile16 --max-calls=64 --progress=8192' > /run/p0/sample-command.txt
# BusyBox timeout preserves the program/raw signal status; it does NOT supply
# GNU timeout's 124 convention. Its watchdog targets this child, never PID 1.
"$B" timeout -s TERM -k 5 30 /p0/ld16-fixed-replay \
    /guest/bzImage /guest/initramfs.gz 1536 32768 native \
    --profile16 --max-calls=64 --progress=8192 \
    < /dev/null > /run/p0/serial.log 2> /run/p0/runner.log
sample_rc=$?
printf '%s\n' "$sample_rc" > /run/p0/sample-raw-status.txt
"$B" cat /proc/uptime > /run/p0/sample-end-uptime.txt
printf 'EXITED_RAW_STATUS_%s\n' "$sample_rc" > /run/p0/sample-status.txt
printf 'Guest child ended with raw status %s; this is not a shell-success verdict.\n' "$sample_rc"
exit 0
