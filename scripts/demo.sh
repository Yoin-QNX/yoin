#!/usr/bin/env bash
# Drive the serial console. Use an exit marker after every guest command.
set -eo pipefail
cd "$(dirname "$0")/.."
if [[ $# -gt 1 || ( $# -eq 1 && $1 != --test ) ]]; then
    echo 'usage: scripts/demo.sh [--test]' >&2
    exit 2
fi
mkdir -p build
scripts/vm-create.sh "$@" > build/image.log || { cat build/image.log >&2; exit 2; }
out=$(mktemp -d build/run.XXXXXX)
echo "Serial log and measurements in $out"
coproc VM { exec ./scripts/vm-run.sh; }
vm_pid=$VM_PID
trap 'kill "$vm_pid" 2>/dev/null || true' EXIT
exec 3<&"${VM[0]}" 4>&"${VM[1]}"
read_line() {
    IFS= read -r -t 40 line <&3 || { echo "Serial timeout or EOF. See $out/serial.log" >&2; exit 2; }
    line=${line//$'\r'/}
    printf '%s\n' "$line" >> "$out/serial.log"
}
guest() {
    local command=$1
    printf '%s; echo ATR_STATUS=$?\r' "$command" >&4
    while read_line; do
        if [[ $line =~ ^ATR_STATUS=([0-9]+)$ ]]; then
            status=${BASH_REMATCH[1]}
            break
        fi
        [[ $line == *'echo ATR_STATUS='* ]] || printf '%s\n' "$line"
    done
}
collect() {
    local name=$1 rc=$status
    if ((rc > 1)); then echo "checker failed with $rc" >&2; exit 2; fi
    echo "$rc" > "$out/$name.exit"
    guest "cat /tmp/$name.json" > "$out/$name.json"
    [[ $status == 0 ]] || exit 2
}
while read_line; do [[ $line == *'Startup complete'* ]] && break; done
guest 'echo ATR_READY' >/dev/null
guest 'uname -a; pidin info' | sed 's/[[:space:]]*$//' | tee "$out/target.txt"
for name in reply-after-work reply-first reset worker; do
    guest "crc-service $name --$name & sleep 0.2"
    guest "afterreply $name --demo --tid 1 --json /tmp/$name.json"
    collect "$name"
done
if [[ ${1:-} == --test ]]; then
    echo "Move the probe to priority 32 and repeat the reset sweep"
    guest 'afterreply reset --demo --tid 1 --probe 32 --json /tmp/shift.json'
    collect shift
    guest 'on -C 0 sdk-sample -s >/tmp/sdk.log & sleep 0.2'
    guest 'afterreply myname --request 040200002a000000 --second 040200002b000000 --trials 3 --range 29:31 --json /tmp/sdk.json'
    collect sdk
    echo "Checking six expected errors (exit 2)"
    for bad in 'missing --request 01' 'worker --request xx' 'worker --demo --budget 0' 'worker --demo --range 42:9' 'worker --demo --cpu 1' 'worker --request 00'; do
        guest "afterreply $bad" >/dev/null
        if [[ $status != 2 ]]; then echo "Expected input or IPC error: $bad" >&2; exit 2; fi
    done
fi
printf '\001x' >&4
wait "$vm_pid"
trap - EXIT
python3 scripts/report.py "$out" "$@"
