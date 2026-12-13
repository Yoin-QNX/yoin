#!/usr/bin/env bash
# Standalone experiment. A separate VM keeps the dashboard image unchanged.
set -eo pipefail
cd "$(dirname "$0")/.."
make priority-probe
root=$PWD
export QNX_VM_DIR="$root/build/priority-vm"
mkdir -p "$QNX_VM_DIR"
(
    cd "$QNX_VM_DIR"
    if [[ ! -f local/options ]]; then
        mkqnximage --type=qemu --arch=x86_64 --cpu=2 --ram=1024M \
            --hostname=priority --ssh-ident=none --noprompt
    fi
    cp "$root/build/x86_64/probe" local/probe
    entry='[perms=555] bin/probe=local/probe'
    grep -Fqx "$entry" local/snippets/system_files.custom || echo "$entry" >> local/snippets/system_files.custom
    mkqnximage --build --noprompt
)
coproc VM { exec ./scripts/vm-run.sh; }
vm_pid=$VM_PID
trap 'kill "$vm_pid" 2>/dev/null || true' EXIT
exec 3<&"${VM[0]}" 4>&"${VM[1]}"
next_line() {
    IFS= read -r -t 30 line <&3 || { echo "QEMU serial timeout or EOF" >&2; exit 1; }
    line=${line//$'\r'/}
    printf '%s\n' "$line" >> build/priority-console.txt
}
: > build/priority-console.txt
while next_line; do [[ $line == *'Startup complete'* ]] && break; done
for order in forward reverse; do
    printf '\rprobe %s\r' "$order" >&4
    result=build/priority-$order.csv
    : > "$result.tmp"
    while next_line; do
        [[ $line == 'PROBE COMPLETE' ]] && break
        if [[ $line == mode,caller,* || $line =~ ^(before|after|worker|fixed|reset|burst|offload|quiet), ]]; then
            echo "$line" >> "$result.tmp"
        fi
    done
    [[ $(wc -l < "$result.tmp") == 301 ]] || { echo "Incomplete capture" >&2; exit 1; }
    mv "$result.tmp" "$result"
    echo "Saved $result"
done
printf '\001x' >&4
wait "$vm_pid"
trap - EXIT
