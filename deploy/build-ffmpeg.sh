#!/usr/bin/env bash
set -euo pipefail
prefix=${1:-"$PWD/third_party/FFmpeg"}
prefix=$(realpath -m "$prefix")
cross=${CROSS_COMPILE:-aarch64-linux-gnu-}
work=${BUILD_DIR:-"$HOME/.cache/v1-ffmpeg-arm64"}
mkdir -p "$work"
cd "$work"
if [[ ! -f src.tar.gz ]]; then
    curl -fL --retry 3 https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/refs/tags/n7.1.6 -o src.tar.gz
fi
echo "49aad8687dbbe198ddedff319716fc6e2bbff34e8ed20b633c6ff174abaabc90  src.tar.gz" | sha256sum -c -
tar xf src.tar.gz
cd FFmpeg-n7.1.6
extra=()
if [[ -n "${SYSROOT:-}" ]]; then extra+=("--sysroot=$SYSROOT"); fi
./configure --prefix="$prefix" --enable-cross-compile --arch=aarch64 --target-os=linux \
    --cross-prefix="$cross" "${extra[@]}" --disable-autodetect --disable-doc --disable-programs \
    --disable-everything --disable-avdevice --disable-avfilter --disable-swresample \
    --disable-swscale --disable-debug --enable-network --enable-muxer=rtsp,flv,rtp,mp4 \
    --enable-encoder=aac --enable-protocol=rtmp,tcp,udp,rtp --enable-parser=h264 --enable-static --disable-shared --enable-pic
make -j"${JOBS:-$(nproc)}"
make install
