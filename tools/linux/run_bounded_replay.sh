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
# Periodic samples are not terminal evidence. Match the replay CLI's full
# terminal record before crediting an exact count or a specific guest stop.
terminal=$(sed -nE 's/^stop=([^[:cntrl:]]+) rip=([0-9a-f]{16}) retired=([0-9]+) opcode=[0-9a-f]+ memory=[0-9a-f]{16} port=[0-9a-f]{4} calls=[0-9]+ rcx=[0-9a-f]{16}$/\2 \3 \1/p' stop.log | tail -n1)
if [[ -n "$terminal" ]]; then
    read -r terminal_rip terminal_retired terminal_reason <<< "$terminal"
    printf 'terminal_retired=%s\nterminal_rip=%s\nterminal_reason=%s\n' \
        "$terminal_retired" "$terminal_rip" "$terminal_reason" | tee -a result.txt
else
    printf 'terminal_retired=not_recorded\n' | tee -a result.txt
fi
case "$status" in
    3)
        if [[ -z "$terminal" ]]; then
            echo 'termination=missing_guest_stop' | tee -a result.txt
            exit 1
        elif [[ "$terminal_reason" != 'guest instruction budget exhausted' ]]; then
            termination=guest_stop
        elif grep -Fqx 'runner-call limit reached' stop.log; then
            termination=runner_call_limit
        # The CLI interprets budgets in decimal, including leading zeroes.
        elif [[ "$5" =~ ^0*([1-9][0-9]{0,9})$ && "$terminal_retired" == "${BASH_REMATCH[1]}" ]]; then
            termination=instruction_budget
        else
            termination=early_engine_stop
        fi ;;
    124) termination=wall_timeout ;;
    *)
        echo 'termination=replay_error' | tee -a result.txt
        exit 1 ;;
esac
printf 'termination=%s\n' "$termination" | tee -a result.txt
