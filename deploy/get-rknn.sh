#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
dest=${1:-"$root/third_party/librknn_api"}
base=rknpu2/runtime/Linux/librknn_api
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fetch() {
    local path=$1 hash=$2 file="$tmp/${1##*/}" url
    for url in "https://raw.githubusercontent.com/airockchip/rknn-toolkit2/v2.3.2/$base/$path" \
               "https://cdn.jsdelivr.net/gh/airockchip/rknn-toolkit2@v2.3.2/$base/$path"; do
        if curl -fsSL --connect-timeout 10 --max-time 120 "$url" -o "$file" &&
           echo "$hash  $file" | sha256sum -c -; then
            return 0
        fi
    done
    echo "Download or checksum failed: $path" >&2
    exit 1
}

fetch include/rknn_api.h c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a
fetch aarch64/librknnrt.so d31fc19c85b85f6091b2bd0f6af9d962d5264a4e410bfb536402ec92bac738e8
LC_ALL=C readelf -h "$tmp/librknnrt.so" | grep 'Machine:.*AArch64'
install -D -m 644 "$tmp/rknn_api.h" "$dest/include/rknn_api.h"
install -D -m 644 "$tmp/librknnrt.so" "$dest/aarch64/librknnrt.so"
echo "RKNN 2.3.2 installed in $dest"