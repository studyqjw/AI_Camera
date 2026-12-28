# MP4 录像、分段与断电恢复

使用仓库随附的 ARM64 FFmpeg 或用 `bash deploy/build-ffmpeg.sh` 重建，编译时开启 `V1_FFMPEG=ON`。旧版仅支持推流的静态库需要一起更新。录像不要求设置推流地址。

## 录制

以下示例假定 /dev/video11 是已配置好的 ISP 输出节点，当前目录可写。按 Ctrl+C 正常停止。

```bash
# 单个 MP4，录制 300 帧
V1_SEGMENT_SECONDS=0 ./app /dev/video11 case.mp4 300

# 4K 采集，1080p 录像，连续运行，每段约 5 分钟
V1_CAMERA_FORMAT=NV12 V1_CAMERA_WIDTH=3840 V1_CAMERA_HEIGHT=2160 \
V1_CAMERA_FPS=30 V1_RECORD_WIDTH=1920 V1_RECORD_HEIGHT=1080 \
V1_RECORD_BITRATE=8000000 V1_RECORD_GOP=30 V1_SEGMENT_SECONDS=300 \
./app /dev/video11 patrol.mp4 0
```

- 输出名以 .mp4 结尾时使用分片 MP4（fMP4），只封装 H.264 视频。未指定路径时仍使用 test.h264 裸流，裸流沿用覆盖写入行为，不提供分段和恢复保护。
- V1_SEGMENT_SECONDS 留空或为 0 时使用单文件。正整数表示目标秒数，只能用于 MP4。按写入帧数和配置帧率计算播放时长，达到目标后在下一 IDR 前切段。掉帧时播放时长可能短于现场实际时长。当前支持无 B 帧、每包一个访问单元的同步 MPP 编码。
- 分段名为 patrol-000001.mp4、patrol-000002.mp4 等。重启时跳过已有文件和遗留的 .part。单文件模式遇到重名报错。存储写满时停止并报告错误，不自动删除旧录像。
- 目标文件系统需要支持目录 fsync 和 Linux renameat2 的 RENAME_NOREPLACE。上线前用实际存储卡完成短录、停止、重启和回放验证。

## 中断保护和恢复

每个文件先写入 .mp4.part。初始化信息和目录项同步落盘。下一个 IDR 到达后，FFmpeg 输出上一组图像的 moof 和 mdat，程序刷新缓冲并调用 fdatasync。正常关闭时写入尾部、同步文件，再原子改名并同步父目录。同步操作可能增加写入延时，可用 V1_STATS=1 观察录像队列和写入耗时。

意外断电可能丢失当前 GOP、尚在队列中的帧及存储设备未持久化的数据。若首个 GOP 尚未写出，文件可能只有初始化信息。较短 GOP 可缩短等待时间，也会增加关键帧和同步频率。实际效果受文件系统和存储介质影响。

先确认录像进程已停止。保留原件，在 Linux 上用 Python 3 提取完整片段至一个新文件。

```bash
python3 deploy/recover-mp4.py patrol-000002.mp4.part recovered.mp4
ffprobe -v error -count_frames -show_entries stream=width,height,nb_read_frames recovered.mp4
```

工具只处理本程序生成的 fMP4，检查顶层盒子的顺序和长度，跳过未完成的尾部。它不修复片段内部损坏。没有完整片段或目标已存在时返回错误。恢复后仍需解码检查，保留原始 .part 供核对。

## 主机集成测试

需要 Linux、g++、Python 3、带 libx264 的 ffmpeg，以及主机架构的 FFmpeg 7.1 开发库和 ffprobe。前缀目录应包含 include、lib 和 bin/ffprobe。测试使用临时目录并向测试子进程发送 SIGKILL。

```bash
ffmpeg -f lavfi -i testsrc2=size=320x240:rate=25 -frames:v 30 -c:v libx264 \
  -bf 0 -g 30 -x264-params aud=1:scenecut=0 -f h264 sample.h264
python3 tests/test-mp4.py /usr sample.h264
```

测试将一个 GOP 重复写入，逐帧验证分段后的尺寸、首帧和时间戳，检查重名保护、进程中断和尾部截断恢复。真实断电测试请在非生产测试卡上进行，重启后核对已封口文件和最后一个 .part 的可解码帧数。
