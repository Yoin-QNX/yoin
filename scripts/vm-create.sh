#!/bin/sh
# Build an isolated two-CPU QNX 8.0 image containing yoin and the demo recorder.
# --test also adds the unmodified name_attach server from the installed QNX manual.
# YOIN_EXTRA="bin/name=/host/path lib/libx.so.1=/host/path" adds more files to /system.
set -eu
cd "$(dirname "$0")/.."
make all
bins="yoin yoin-recorder"
if [ "${1:-}" = "--test" ]; then
    scripts/sdk-sample.sh
    bins="$bins sdk-sample"
fi
repo=$PWD
vm=${QNX_VM_DIR:-"$HOME/yoin-vm"}
mkdir -p "$vm"
cd "$vm"
set -- --type=qemu --arch=x86_64 --cpu=2 --ram=1024M --hostname=yoin --ssh-ident=none --noprompt
if [ ! -f local/options ]; then
    mkqnximage "$@"
fi
snippet=local/snippets/system_files.custom
# Keep other local additions; refresh only the entries this script owns.
sed -E '/=local\/yoin-files\//d' "$snippet" > "$snippet.tmp"
rm -rf local/yoin-files && mkdir -p local/yoin-files
for name in $bins; do
    cp "$repo/build/x86_64/$name" "local/yoin-files/$name"
    echo "[perms=555] bin/$name=local/yoin-files/$name" >> "$snippet.tmp"
done
for pair in ${YOIN_EXTRA:-}; do
    dest=${pair%%=*}
    src=${pair#*=}
    case $src in /*) ;; *) src="$repo/$src" ;; esac
    cp "$src" "local/yoin-files/${dest##*/}"
    echo "[perms=555] $dest=local/yoin-files/${dest##*/}" >> "$snippet.tmp"
done
mv "$snippet.tmp" "$snippet"
mkqnximage "$@" --build
