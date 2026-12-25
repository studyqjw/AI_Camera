#!/usr/bin/env bash
set -euo pipefail
dest=${1:-"$PWD/mediamtx-arm64"}
mkdir -p "$dest"
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
curl -fL --retry 3 https://github.com/bluenviron/mediamtx/releases/download/v1.23.0/mediamtx_v1.23.0_linux_arm64.tar.gz -o "$tmp"
echo "012019f4a4b63f3b6a0fded157ec849b0731e16a650e074ce0111f6769dbb8ef  $tmp" | sha256sum -c -
tar -xzf "$tmp" -C "$dest" mediamtx LICENSE
cp "$(dirname "$0")/mediamtx.yml" "$dest/"
