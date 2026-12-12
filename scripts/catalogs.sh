#!/bin/sh
# Fetch public metadata only. Never run code from a catalog.
set -eu
cd "$(dirname "$0")/.."
mkdir -p catalogs
tmp=$(mktemp -d catalogs/.download.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
fetch() {
    file=$1
    digest=$2
    if printf '%s  %s\n' "$digest" "catalogs/$file" | sha256sum --check --status 2>/dev/null; then
        return
    fi
    echo "Fetching $file"
    curl --fail --silent --show-error --location --proto '=https' --retry 2 "$3" -o "$tmp/$file"
    printf '%s  %s\n' "$digest" "$tmp/$file" | sha256sum --check --status || {
        echo "Checksum mismatch for $file" >&2
        exit 1
    }
    mv "$tmp/$file" "catalogs/$file"
}
vss=https://github.com/COVESA/vehicle_signal_specification/releases/download
fetch qpp.json f082916d52999c93d0c39c66fe0e0349705fdb7b0872c11d46cc837aca3c0421 \
    https://raw.githubusercontent.com/qnx/qnx-posix-publish-subscribe/b5ca892f37464bea4ff88db3fdbbb2cc651da6a8/signal-framework/signal-service/etc/signal_catalog.json
fetch vss3.json b992739342470caf9e8383428d1123dc7c342991aa074d1145cf1080ad9863f9 "$vss/v3.0/vss_rel_3.0.json"
fetch vss4.json 925d9e1b5bd187694b3e03051a50777fdd5b46a5a5c4f48fd49ca270a07cdc50 "$vss/v4.0/vss_rel_4.0.json"
fetch vss6.json bef9ad501b38edd60e7b903cb39ba5b8f0864a984595b3e901d6efa3f06bdb70 "$vss/v6.1/vss.json"
