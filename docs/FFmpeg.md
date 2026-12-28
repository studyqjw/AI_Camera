# V1 · RK3588 上用 FFmpeg 发布 H.264 到 MediaMTX

## 工作方式

主码流可由 VideoWriter 保存为 .h264，也可由 Mp4Writer 保存为 [分片 MP4](MP4.zh-CN.md)。V1_FFMPEG 编译开启后，只有设置 V1_RTSP_URL 或 V1_RTMP_URL 才会启动独立子码流。V1_RTSP_BIND 已移除。app 是发布端，监听端口的是独立运行的 MediaMTX。若仅要同时提供 RTSP 和 RTMP 播放，向 MediaMTX 发布一次就够了。

默认采集 YUYV 640×480 30fps，经 RGA 转 NV12，在 YOLO 回调之前分发。网络分支直接编码原始尺寸 NV12，默认 640×480，4 Mbps，GOP 30。FFmpeg 用 libavformat 封装，不二次编码。两路发布各有队列和线程，共享编码帧，满 15 帧时清空积压并等待 IDR；失败后约 3 秒重试，等待下一 IDR。网络侧按单调时钟、无 B 帧、每次 write 一个 Annex B 访问单元处理，尾部缓存不保证全部送达。适用于当前同步 MPP 纯视频配置，网络分支不包含 AAC 或 B 帧重排。网络故障不终止本地录像。使用 IP 可减少 DNS 等待。

## 1. 同步到 Ubuntu 工程

按仓库目录结构同步，保留根目录的 aarch64-toolchain.cmake 和 third_party/mpp/lib/。第三方依赖放在 third_party/ 下。

## 2. 使用 Ubuntu 虚拟机交叉编译

以下命令在项目根目录执行。建议在 Linux 文件系统中构建。交叉编译器的 glibc 和 libstdc++ 版本不能超过板端支持的版本。使用原来成功的工具链；若需要自定义前缀，设置 CROSS_COMPILE=/path/to/bin/aarch64-linux-gnu-，仅在有完整目标 sysroot 时设置 SYSROOT。

    cd ~/桌面/V2
    sudo apt update
    sudo apt install -y build-essential cmake curl ca-certificates gcc-aarch64-linux-gnu g++-aarch64-linux-gnu
    bash deploy/build-ffmpeg.sh "$PWD/third_party/FFmpeg"
    bash deploy/get-mediamtx.sh "$PWD/mediamtx-arm64"

脚本固定 FFmpeg n7.1.6 和 MediaMTX v1.23.0 并校验 SHA256。FFmpeg 采用静态库，只构建 libavformat、libavcodec、libavutil。无需板端安装 ffmpeg 命令行或 GStreamer。网络 URL 仅支持 rtsp:// 和 rtmp://。若 Windows 复制后脚本出现回车错误，执行 sed -i 's/\r$//' deploy/*.sh 。

已编好的 MPP 可直接复用。若缺失，先执行

    cmake -S third_party/mpp -B build/mpp -DCMAKE_TOOLCHAIN_FILE="$PWD/aarch64-toolchain.cmake"
    cmake --build build/mpp --target rockchip_mpp -j$(nproc)
    mkdir -p third_party/mpp/lib
    cp -L build/mpp/mpp/librockchip_mpp.so third_party/mpp/lib/

确认 third_party/RGA/include/rga/im2d.h、third_party/RGA/lib/librga.so 和 third_party/mpp/lib/mpp/librockchip_mpp.so 存在。使用独立入口编译

    cmake -S . -B build/ffmpeg -DCMAKE_TOOLCHAIN_FILE="$PWD/aarch64-toolchain.cmake" -DV1_FFMPEG=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build/ffmpeg -j$(nproc)
    file build/ffmpeg/app mediamtx-arm64/mediamtx
    readelf -d build/ffmpeg/app | grep -E 'NEEDED|RUNPATH'

可通过 -DMPP_LIB、-DRGA_LIB、-DRGA_INCLUDE 和 -DV1_FFMPEG_ROOT 指定依赖的绝对路径。原 cmake -S deploy 入口仍可使用。

## 3. 部署到 NFS

在 Ubuntu 执行。使用单独的 v1-ff 目录，避免覆盖旧版；再次复制前先停止该目录中的程序。

    dst=/home/lubancat/nfs_share/v1-ff
    mkdir -p "$dst/lib"
    cp build/ffmpeg/app mediamtx-arm64/{mediamtx,mediamtx.yml,LICENSE} "$dst/"
    cp -L third_party/mpp/lib/librockchip_mpp.so "$dst/lib/librockchip_mpp.so.1"
    cp -L third_party/RGA/lib/librga.so "$dst/lib/librga.so.2"
    chmod +x "$dst/app" "$dst/mediamtx"

如果 readelf 中 RGA 的 NEEDED 名称带版本后缀，按该名称一并部署。必须用匹配 third_party/mpp/inc 的库，避免 mpp_enc_cfg_create 未定义。

## 4. RK3588 开发板运行

终端一，保持运行

    cd /mnt/nfs/v1-ff
    ldd -r ./app
    ./mediamtx ./mediamtx.yml

终端二，确认监听并启动本地录像 + 发布

    cd /mnt/nfs/v1-ff
    ss -lntp | grep -E '8554|1935'
    V1_RTSP_URL=rtsp://127.0.0.1:8554/live/camera V1_RTMP_URL=rtmp://127.0.0.1:1935/live/rtmp ./app /dev/video0 record.h264 0

0 表示持续运行，Ctrl+C 收尾录像。每次会覆盖同名录像。可省略任一变量；全部省略仅录像。向远端 RTMP 推送时只需替换 V1_RTMP_URL，确保远端接收端允许发布。不能同时向同一 MediaMTX 路径发布两路，否则会发生发布冲突。使用不同路径便于单独验证。

配置只允许开发板回环发布，回环和 192.168.137.0/24 读取。若实际网段不同，修改 deploy/mediamtx.yml 中的 ips 后部署。使用明文且允许该网段匿名读，限可信局域网。勿将推流密钥写入仓库或公开日志。

## 5. Ubuntu 或 Qt 客户端验证

等待 MediaMTX 输出 is publishing to path，可能需要几秒。客户端使用板端 IP。

    ffplay -rtsp_transport tcp rtsp://192.168.137.99:8554/live/camera
    ffplay rtmp://192.168.137.99:1935/live/rtmp

若仅发布 RTSP，MediaMTX 也能从同一路径提供 RTMP 拉流，例如 rtmp://192.168.137.99:1935/live/camera 。

Connection refused 先看服务监听；no stream is available 检查发布路径、等待 IDR 和服务端注册。若无子码流，检查构建输出中的 V1 FFmpeg publishing enabled、环境变量和第二个 MPP 上下文是否初始化成功。若报 GLIBC 或 GLIBCXX 版本错误，使用目标板适配的工具链重新构建 FFmpeg 和应用。
