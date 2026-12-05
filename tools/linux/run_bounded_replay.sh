#!/usr/bin/env bash
# Keep evidence from the original run, including when it reaches the wall limit.
set -euo pipefail
if [[ $# != 7 ]]; then
    echo "usage: $0 REPLAY BZIMAGE INITRD RAM_MIB BUDGET WALL PROGRESS" >&2
    exit 2
fi
status=0
timeout "$6" "$1" "$2" "$3" "$4" "$5" reference "--progress-every=$7" > serial.log 2> stop.log || status=$?
printf 'exit=%s\n' "$status" | tee result.txt
cat stop.log
tail -c 16384 serial.log
if grep -Eq $'^SKRILLEX_INIT_OK\r?$' serial.log; then
    init=observed
else
    init=not_observed
fi
printf 'LINUX_INIT_MARKER=%s\n' "$init" | tee -a result.txt

last_progress=$(sed -nE 's/^progress retired=([0-9]+) rip=([0-9a-f]{16})$/\1 \2/p' stop.log | tail -n1)
if [[ -n "$last_progress" ]]; then
    read -r retired rip <<< "$last_progress"
    printf 'last_progress_retired=%s\nlast_progress_rip=%s\n' "$retired" "$rip" | tee -a result.txt
else
    printf 'last_progress_retired=not_recorded\n' | tee -a result.txt
fi
case "$status" in
    3)
        if grep -q '^stop=guest instruction budget exhausted rip=' stop.log; then
            termination=instruction_budget
        elif grep -q '^stop=' stop.log; then
            termination=guest_stop
        else
            echo 'termination=missing_guest_stop' | tee -a result.txt
            exit 1
        fi ;;
    124) termination=wall_timeout ;;
    *)
        echo 'termination=replay_error' | tee -a result.txt
        exit 1 ;;
esac
printf 'termination=%s\n' "$termination" | tee -a result.txt
