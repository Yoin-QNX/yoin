#!/bin/sh
# Build in a dedicated directory outside the checkout.
set -eu
cd "$(dirname "$0")/.."
make all
vm=${QNX_VM_DIR:-"$HOME/qnx-vm"}
mkdir -p "$vm"
repo=$PWD
cd "$vm"
set -- --type=qemu --arch=x86_64 --cpu=2 --ram=1024M --hostname=signalfit --ssh-ident=none --noprompt
if [ ! -f local/options ]; then
    mkqnximage "$@"
fi
for name in hello fl-reader; do
    cp "$repo/build/x86_64/$name" "local/$name"
    entry="[perms=555] bin/$name=local/$name"
    if ! grep -Fqx "$entry" local/snippets/system_files.custom; then
        printf '%s\n' "$entry" >> local/snippets/system_files.custom
    fi
done
mkqnximage "$@" --build
