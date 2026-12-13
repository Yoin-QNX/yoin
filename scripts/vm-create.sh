#!/bin/sh
# Create an isolated two-core image. Add the local manual sample only for tests.
set -eu
cd "$(dirname "$0")/.."
make all
bins="afterreply crc-service"
if [ "${1:-}" = "--test" ]; then
    scripts/sdk-sample.sh
    bins="$bins sdk-sample"
fi
repo=$PWD
vm=${QNX_VM_DIR:-"$HOME/afterreply-vm"}
mkdir -p "$vm"
cd "$vm"
set -- --type=qemu --arch=x86_64 --cpu=2 --ram=1024M --hostname=afterreply --ssh-ident=none --noprompt
if [ ! -f local/options ]; then
    mkqnximage "$@"
fi
snippet=local/snippets/system_files.custom
# Preserve other user additions when refreshing the generated entries.
sed -E '/^\[perms=555\] bin\/(crc-service|afterreply|sdk-sample)=local\//d' "$snippet" > "$snippet.tmp"
for name in $bins; do
    cp "$repo/build/x86_64/$name" "local/$name"
    echo "[perms=555] bin/$name=local/$name" >> "$snippet.tmp"
done
mv "$snippet.tmp" "$snippet"
mkqnximage "$@" --build
