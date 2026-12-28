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

- 输出名以 .mp4 结尾时使用分片 MP4（fMP4），默认封装 H.264，可开启 AAC 音轨。未指定路径时仍使用 test.h264 裸流，裸流沿用覆盖写入行为，不提供分段和恢复保护。
- V1_SEGMENT_SECONDS 留空或为 0 时使用单文件。正整数表示目标秒数，只能用于 MP4。按写入帧数和配置帧率计算播放时长，达到目标后在下一 IDR 前切段。掉帧时播放时长可能短于现场实际时长。当前支持无 B 帧、每包一个访问单元的同步 MPP 编码。
- 分段名为 patrol-000001.mp4、patrol-000002.mp4 等。重启时从同组文件和遗留 .part 的最大编号继续。连续录像且不分段时，单文件遇到重名报错。默认不自动删除旧录像。
- 目标文件系统需要支持目录 fsync 和 Linux renameat2 的 RENAME_NOREPLACE。上线前用实际存储卡完成短录、停止、重启和回放验证。

## ALSA 采集、AAC 音轨与录像水印

默认不打开麦克风，也不绘制水印。在板端用 `arecord -l` 和 `arecord -L` 核对采集设备，替换示例中的声卡和设备编号。音频要求运行时有 libasound.so.2，FFmpeg 需启用原生 AAC 编码器。仓库附带的 ARM64 库和 deploy/build-ffmpeg.sh 均已更新。外部 FFmpeg 安装需同步重建。

```bash
V1_AUDIO_DEVICE=plughw:0,0 V1_AUDIO_BITRATE=128000 \
V1_OSD=1 V1_OSD_ID=RK-01 V1_OSD_TEXT="PATROL 01" \
V1_SEGMENT_SECONDS=300 ./app /dev/video11 patrol.mp4 0
```

| 变量 | 默认值 | 作用 |
|---|---|---|
| V1_AUDIO_DEVICE | 空 | 设为 default 或具体 ALSA PCM 名称开启本地 MP4 音轨。设备打开失败时报告错误 |
| V1_AUDIO_BITRATE | 128000 | AAC 目标码率，允许 32000 到 320000 bit/s |
| V1_OSD | 0 | 1 在本地录像上烧录 REC 和系统本地日期时间，支持 H.264 和 MP4 |
| V1_OSD_ID | 空 | 设备编号 |
| V1_OSD_GPS | 空 | 固定坐标文本，例如 31.2304,121.4737。未接入实时定位，请勿将固定坐标当成实时位置 |
| V1_OSD_TEXT | 空 | 自定义水印 |

每个可选文本最多 40 个 ASCII 字符，可使用英文字母、数字、空格和 `-+.,:/_`，英文字母按大写显示。请设置板端时区和系统时间。水印在录像缩放后绘制；原尺寸录像开启水印时增加一次 NV12 复制，保持 AI 输入和网络画面不变。极小画面可能裁掉文字。网络推流仍为纯视频。

### 同步和缓存

- 独立线程按 48 kHz、双声道、S16_LE 读取 PCM，结合 ALSA 剩余采样数估计采集时刻。录像线程把交错样本转为平面浮点交给 FFmpeg AAC 编码器。启动前或采集短暂中断时缺失的样本补静音。持续无数据约两秒或不可恢复的采集错误会报告失败。
- 开启音频后，视频使用 V4L2 单调时间戳，不可用时取应用出队时刻。每个 MP4 以首帧为零点，根据经过的时间从 PCM 缓存取样，按采样数推进音轨。段尾不足一个 AAC 帧时补静音，可能多出约 21.3 ms。关闭音频时沿用固定帧率时间轴。分段和预录、延录的触发条件仍按视频帧数计算。
- 事件模式待机期间也采集声音。音频历史缓存独立于 V1_PRE_BUFFER_MIB，PCM 每秒约 192 kB。预录时额外保留一个 GOP 和调度余量，预录秒数加 GOP 秒数向下取整再加 1 不得超过 300。音频从录像分支打开输出时开始，最初少量画面可能早于首个可用样本。
- 建议在实际设备上通过同时拍手和取景测试起始偏移，长录后再次拍手核对漂移。用 `ffprobe -v error -show_streams patrol-000001.mp4` 检查两条流。音轨时长接近视频时长不能单独证明口型同步。

## 循环录像与剩余空间

以下示例每段约 5 分钟，最多保留 48 个已封口的循环录像文件，并检查 512 MiB 的剩余空间阈值。建议使用独立录像目录，每个文件名前缀只运行一个写入进程。需长期保留的证据请另行归档。

```bash
V1_SEGMENT_SECONDS=300 V1_MAX_SEGMENTS=48 V1_MIN_FREE_MIB=512 \
./app /dev/video11 patrol.mp4 0
```

| 变量 | 默认值 | 行为 |
|---|---|---|
| V1_MAX_SEGMENTS | 0 | 正整数启用循环，要求设置分段秒数。封口后按编号从小到大清理超额文件 |
| V1_MIN_FREE_MIB | 0 | 正整数启用剩余空间检查。创建文件前和后续 IDR 到来时检查，低于阈值时按需提前淘汰旧段。未启用循环时直接报错停止 |

循环模式需要文件系统支持 Linux 用户扩展属性。仅清理当前用户拥有、同前缀、带匹配 `user.v1.loop` 标记的已封口普通文件。未标记文件、符号链接、多重硬链接、.part 和其他组不参与淘汰。标记写入失败会报错停止。旧版文件不计入保留数量。

剩余空间按当前用户可用块计算。预计全部候选文件也无法释放足够空间时停止，不删除候选文件。清理后重新检查实际可用量。阈值检查不预分配磁盘空间，GOP 写入和其他进程仍可能耗尽存储。异常停止后按下文处理遗留文件。

## 预录与延录

默认连续录像。事件模式在待机时保持采集和编码，收到开始信号才创建编号文件。以下命令在同一个 Bash 会话内分步执行，等待启动日志显示事件模式就绪后再触发。

```bash
V1_EVENT_MODE=1 V1_PRE_SECONDS=10 V1_POST_SECONDS=15 V1_PRE_BUFFER_MIB=64 \
V1_RECORD_GOP=30 ./app /dev/video11 event.mp4 0 &
pid=$!
# 事件开始
kill -USR1 "$pid"
# 事件结束，继续录制 15 秒
kill -USR2 "$pid"
# 完成所有事件后终止进程
kill -TERM "$pid"
```

- V1_PRE_SECONDS 和 V1_POST_SECONDS 默认为 0。正值要求启用 V1_EVENT_MODE=1。时长按编码帧数计算，延录中再次开始会取消倒计时，下次结束重新延录。信号状态在编码帧到达时读取，两帧之间的短脉冲可能被合并。
- 预录缓存保存压缩视频，按 GOP 淘汰以便独立解码。可能比目标多保留不足一个 GOP。启动不久、上次录像刚结束或达到 V1_PRE_BUFFER_MIB 上限（默认 64 MiB 压缩数据）时，实际预录可能更短。没有可用历史时从下一 IDR 起录。
- 可与分段和循环参数组合。未开启循环时事件文件不会自动清理。进程退出、帧数到限或采集出错会提前结束延录。需要完整延录时使用帧数 0，并等待文件封口后再终止进程。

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
# 另需 libasound.so.2、ALSA file/null 插件、AAC 编码器和支持 AAC 解码的 ffprobe
V1_TEST_AUDIO=1 python3 tests/test-mp4.py /usr sample.h264
```

测试将一个 GOP 重复写入，逐帧验证分段后的尺寸、首帧和时间戳，检查重名保护、进程中断和尾部截断恢复。真实断电测试请在非生产测试卡上进行，重启后核对已封口文件和最后一个 .part 的可解码帧数。
