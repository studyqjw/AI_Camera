# V2 项目维护手册

适用源码版本 9dff3b1。目录名是 V2，CMake 工程名仍为 V1Recorder，配置前缀仍为 V1_。本手册把现有行为和建议修改分开。板端耗时、画质与稳定性需要在目标机器测量。

**第一次读**　先看[架构图](Architecture.zh-CN.md)，再跟下面的第 100 帧走一遍。**正在排障**　直接搜日志原文或统计字段。**准备改需求**　跳到第 4 节，改前保存一次基线。

## 1. 跟踪第 100 帧

假设摄像头输出 640×480 NV12，同时打开录像、推流和检测。

1. [main.cpp](../main.cpp) 读配置、注册信号、按需开启统计。writer 对象总会构造，只有注册了输出才启动录像。AiBranch 在 run 之前初始化，模型加载失败时摄像头可能还没打开。
2. [Camera.cpp](../camera/Camera.cpp) 的 readFrame 从驱动取帧，把有效行复制到独立内存，归还驱动缓冲。第 100 帧有 307200 字节 Y 和 153600 字节 UV。驱动行跨度可能大于有效宽度，不能直接把整块映射长度当帧长。
3. [VideoPipeline.cpp](../pipeline/VideoPipeline.cpp) 的 captureLoop 将原始帧移入队列。主线程 processLoop 借池槽，把 NV12 的 data 交换进去并传递 sequence。若输入为 YUYV，原始长度为 614400，走 yuyvToNV12。原生 NV12 跳过一次转换，采集复制仍存在。
4. 可写帧转为 [SharedFrame](../common/CameraFrame.hpp)。假设最新有效检测来自第 97 帧，overlay 会在第 100 帧的副本上画第 97 帧的框。网络先接收输出帧，随后 Framefeedback 把第 100 帧**原图**提交给 AI，最后录像接收输出帧。提交顺序不保证完成顺序。
5. 录像与网络分别编码。RTSP 和 RTMP 共用网络编码包，各自发送。如果录像队满，第 100 帧仍可能出现在直播中。最后一个引用释放后槽位归池，原图和标注副本各自计数。

**调试练习**　在 readFrame 返回处、processLoop 的 shared、recordFrames 的 nv12、substreamLoop 的 frame、InferencePool::run 的 task 上分别观察 sequence。另记 AI 的 ticket 和输出框来源 sequence。追查跨线程问题优先抽样打印，单步暂停会人为制造队列积压。不要拿 MPP 的 frameIndex 当摄像头序号。

## 2. 用最小场景定位故障

先在开发板的 app 所在目录运行。以下 Bash 示例用新目录保护已有录像。把 dev 换成实际节点，板上装有 v4l2-ctl 时先查看能力。每次只增加一个分支，保留同一场景、分辨率和帧率。

~~~bash
dev=/dev/video11
out=$(mktemp -d) || exit 1
echo "$out"
v4l2-ctl -d "$dev" --list-formats-ext
(
  unset V1_AI_MODEL V1_RTSP_URL V1_RTMP_URL
  export V1_STATS=1 V1_AI_PROBE=0 V1_CAMERA_FORMAT=AUTO
  V1_RECORD=0 ./app "$dev" unused.h264 300 2>"$out/base.log" || exit 1
  V1_RECORD=0 V1_AI_PROBE=1 ./app "$dev" unused.h264 300 2>"$out/probe.log" || exit 1
  V1_RECORD=1 ./app "$dev" "$out/local.h264" 300 2>"$out/local.log" || exit 1
)
grep 'PipelineStats {"final":true' "$out"/*.log
ffmpeg -v error -f h264 -i "$out/local.h264" -f null -
~~~

第一轮只验证采集和公共处理，第二轮增加空检测器，第三轮单独验证录像。若第一轮失败，先看 base.log 第一条具体错误。探针成功只证明回调和调度能工作。第三轮通过后，分别加入单协议、真实模型、标注，最后再组合。ffmpeg 命令需安装命令行工具，解码无报错后还要查看颜色、运动和尾帧。

| 现场现象 | 第一个检查点 | 下一步 |
|---|---|---|
| 启动后约 10 秒退出 | 默认 300 帧，30 fps 时约 10 秒 | 第三个位置参数填 0 持续运行。录像开启按入队成功计数，关闭按分发计数 |
| No valid camera frame for 5 seconds | capture.empty_reads 与之前的 Incomplete camera frame | 区分 poll 无数据和取到无效帧，查设备、格式、有效长度 |
| 有画面但 rga.frames 为 0 | 启动日志实际格式 | 原生 NV12 正常。录像缩放另看 rga.resize.n |
| 录像和直播同时掉帧 | capture.replaced、pool.misses、ai.overlay | 暂关标注，再关 AI。检查公共线程耗时和引用滞留 |
| 仅录像不连贯 | recording.rejected | 分别查 rga.resize、recording.encode、recording.write 的 p95_us |
| 仅直播卡顿 | network.replaced 与 network.rtsp / rtmp 的 discarded、errors | 前者在编码前，后者在发布端。分别做单协议测试 |
| AI 有日志却无框 | count、ai.overlays、ai.fallback | 查空框、结果年龄、开关和池余量。fallback 只统计实际尝试画框后返回原图 |
| 返回 0 但没有直播 | network.accepted、failures、各协议 sent | 核实构建开关、URL、服务端和播放器。网络成功不在 main 的返回条件中 |
| Ctrl+C 后尾部损坏 | drain、finalize、write 相关日志 | 查 flush 尾包和 close 返回值，避免强杀，核对磁盘空间 |

## 3. 每个模块该改哪里

### 启动、参数与构建

- [AppConfig.hpp](../common/AppConfig.hpp) 定义默认值和两路 encoder()，[AppConfig.cpp](../common/AppConfig.cpp) 的 loadConfig 负责解析。命令为 ./app [设备 [输出文件 [帧数]]]，默认 /dev/video11、test.h264、300。同名裸流会覆盖，MP4 使用独占创建。宽高必须是正偶数，帧率为正整数。
- 采集和分支开关包括 V1_CAMERA_WIDTH、V1_CAMERA_HEIGHT、V1_CAMERA_FPS、V1_CAMERA_FORMAT（AUTO/NV12/YUYV）、V1_STATS=1、V1_RECORD=0、V1_RTSP_URL、V1_RTMP_URL、V1_AI_MODEL、V1_AI_PROBE=1、V1_AI_OVERLAY=0。模型优先于探针。线程数和结果时效目前没有环境变量入口。
- 录像和推流的目标码率分别由 `V1_RECORD_BITRATE` 和 `V1_NETWORK_BITRATE` 设置，单位为 bit/s，默认均为 4000000。RTSP 和 RTMP 共用推流码率。`V1_RECORD_GOP` 设置录像关键帧间隔，默认 60 帧。推流关键帧间隔始终取采集帧率。
- 例如，执行 `export V1_RECORD_BITRATE=8000000 V1_NETWORK_BITRATE=1500000 V1_RECORD_GOP=90` 后启动程序，录像目标为 8 Mbps，推流目标为 1.5 Mbps。三个变量留空时使用默认值。请填十进制正整数，带单位的值（如 `8M`）或超出 MPP 码率字段范围的值会导致启动失败，报错会指出变量名。
- [根 CMake](../CMakeLists.txt) 控制 app、测试、基准和可选源文件。V1_FFMPEG 默认 ON，V1_RKNN 默认 OFF。缺库时依次核对 [Rockchip](../cmake/Rockchip.cmake)、[FFmpeg](../cmake/FFmpeg.cmake)、[RKNN](../cmake/RKNN.cmake) 的实际路径与目标架构。交叉编译看[工具链](../aarch64-toolchain.cmake)，换架构用新构建目录。板端用 file ./app 和 ldd ./app 核对架构及缺库，安装搜索路径含 $ORIGIN/lib。优先修改源文件和构建配置，避免直接改 build、release 里的副本。
- 优化可维护性时，先在配置层统一校验，再传给分支。启动时打印实际尺寸、格式、编码目标和启用的分支，隐藏推流地址里的凭据。用 [AppConfigTest](../tests/AppConfigTest.cpp) 覆盖默认值、边界、非法尾字符和参数优先级。

### IMX415 高分辨率采集

先用 `v4l2-ctl -d /dev/video11 --list-formats-ext` 确认实际 ISP 输出节点及支持的尺寸。下面假定该节点能输出单内存平面的 NV12，帧率为请求值。请按板端情况替换设备名并使用新的输出文件名。

```sh
V1_CAMERA_FORMAT=NV12 V1_CAMERA_WIDTH=3840 V1_CAMERA_HEIGHT=2160 V1_CAMERA_FPS=30 \
V1_RECORD=1 V1_RECORD_WIDTH=1920 V1_RECORD_HEIGHT=1080 V1_RECORD_BITRATE=8000000 \
V1_STATS=1 ./app /dev/video11 imx415-1080p.h264 300
```

录像宽高必须同时指定为不超过采集尺寸的正偶数。RGA 按指定尺寸缩放，建议保持原宽高比。两项都留空时录像保持原分辨率。推流和 AI 输入仍取采集帧。缩小录像不会缩小公共帧池。

检查启动日志里的 stride、sizeimage 和驱动报告的帧率。4K NV12 每帧有效数据为 12441600 字节。采集线程从 MMAP 复制有效行，跳过行尾填充。公共线程交换出空闲 NV12 缓冲或完成 YUYV 转换后，最多留一块同尺寸缓冲供下一帧复用。没有可用缓冲时仍会分配。观察统计中的丢帧和编码耗时，确认设备能持续处理目标帧率。

### 设备、像素与 RGA

| 故障 | 修改位置和做法 | 验收 |
|---|---|---|
| Requested capture format is unsupported | Camera.cpp 的 config 枚举设备格式。先选支持目标尺寸的 ISP 输出，再用 V1_CAMERA_FORMAT 强制对照。新格式需同时修改解析、协商、读帧和 processLoop 分流 | 启动日志与实际协商一致，两种已有格式都可用 |
| Invalid NV12 layout 或斜纹 | config 与 readFrame 对照 bytesperline、sizeimage、bytesused、偏移和映射长度。按驱动跨度定位行，按有效宽度复制，UV 从正确源平面起点读 | 用有行填充的输入验证右边缘、底行和颜色，短帧仍拒绝 |
| 采集卡死 | startStreaming、enqueue、readFrame、release 逐条查 DQBUF 后的正常和错误路径。可恢复丢帧后及时 QBUF，异常退出释放映射 | 连续启动停止，再模拟无数据。500 ms 是一次读等待，5 s 是连续无有效帧门限 |
| YUYV conversion failed | [RgaProcessor.cpp](../hardware/RgaProcessor.cpp) 的 yuyvToNV12 检查源长、宽高、格式和 imcheck。仅录像缩放失败查 resizeNV12 及目标尺寸 | 同一色卡比较原生 NV12、YUYV 转换和缩放输出，观察 rga.failures |

**优化顺序**　设备支持时先对比原生 NV12 和 YUYV 的 cpu_pct、capture.fps 与颜色。readFrame 每帧仍 new[]，而 NV12 swap 会把池中旧内存交给临时帧释放。若分配确实占用明显，可给采集层增加独立的可回收缓冲，明确在最后一个消费者释放后归还。直接保留已 QBUF 的映射指针会读到被驱动覆盖的像素。pool.reallocations 只统计池槽修复，无法反映采集分配次数。

### 调度、队列和内存

[BoundedQueue.hpp](../core/BoundedQueue.hpp) 实现同步与关闭，[FrameQueues.hpp](../core/FrameQueues.hpp) 定容量，各生产者决定满队列策略。调整前先确定愿意牺牲的是延迟、连续性还是内存。

| 缓冲点 | 当前行为 | 修改影响 |
|---|---|---|
| captureLoop 原始队列 | 5 帧，满时替换最旧 | 增大可吸收短抖动，也可能让所有分支读到更旧画面 |
| RecordingBranch::submit | 5 帧，满时拒绝新帧 | 改阻塞会拖住公共线程，采集仍可能丢帧 |
| NetworkBranch::submit | 5 帧，满时替换最旧 | 减小可降低积压，复测替换率和播放流畅度 |
| InferencePool::submit | 共享一个待处理任务，忙时替换 | 改成 FIFO 会增加结果年龄，需同步检查标注时效 |
| 每个 Publisher | 积压到 15 包后再入队触发清理并等 IDR | 不能随意保留依赖已丢参考帧的压缩包 |

[FramePool.cpp](../core/FramePool.cpp) 的 acquire 默认不等待。槽数由 processLoop 按 2 × (SharedFrameQueue::capacity + 1) + workers + 2 分配，默认 17，即使关闭部分分支仍按公式预留。每槽 W × H × 1.5 字节，1080p 共约 50.4 MiB，另算原始队列、驱动、MPP、模型与网络包。改共享容量会同时改变两条队列和池预算。

- pool.peak_used 接近 capacity 时先查新回调是否长期保存 SharedFrame、编码后是否及时 reset。公共借帧失败跳过整帧，标注借帧失败只回退原图，两者都可能增加 misses。建议拆分两处失败计数，再决定是否给标注额外留槽。
- 增加消费者时，异步任务持有 SharedFrame 到硬件完成读取，像素只读。setFrameHandler 会覆盖先前回调，扩展时使用组合回调或显式分发。慢操作交给有界工作队列。
- 停机卡住时沿 run → queue.close → recording.finish → capture.join → inference.finish 查等待点。网络对象在 processLoop 离开作用域时析构并 join。保留 close 唤醒、排空和异常传递。用 [BoundedQueueTest](../tests/BoundedQueueTest.cpp)、[FramePoolTest](../tests/FramePoolTest.cpp)、[VideoPipelineTest](../tests/VideoPipelineTest.cpp) 回归。

### MPP 编码与本地录像

[硬件编码器](../hardware/MppEncoder.cpp) 被录像和网络分别实例化。两路同时出错先查共用实现，单路出错先比对传入的 EncoderConfig 和输出目的地。

1. 初始化失败沿 init → createEncoder → setupConfig → allocateBuffer → getHeader 查第一条失败日志。setupConfig 管 CBR、帧率和 GOP，getHeader 取 SPS/PPS。只调一路码率应先改对应配置，避免在公共编码器内写死。
2. 原图正确但编码后底部绿边，查 copyFrame。源为紧密排列，目标按 horStride、verStride 布局。检查 Y 和 UV 的首地址、逐行复制、填充、同步起止和分配大小。用设备支持且需要对齐的偶数尺寸复测。若复制耗时高，先在 encode 内分开记录 copyFrame、提交和取包耗时，再评估导入硬件缓冲。保留同步和所有权约束。
3. [RecordingBranch.cpp](../recording/RecordingBranch.cpp) 的 recordFrames 等首帧后初始化。仅尺寸不同时缩放。encode 成功可能暂时没有输出，正常结束还要 flush、发送尾包并关闭。encoded、packets 和文件可解码帧数应分别看。编码或写入已失败时避免再次提交。
4. [VideoWriter.cpp](../recording/VideoWriter.cpp) 的 open、write、close 分别查路径权限、剩余空间和最终写回错误。OutputSession 按注册顺序同步发送，新增慢输出会拖住录像。新增相同码流的本地目标可实现 [VideoOutput](../common/VideoOutput.hpp) 并在 main 注册，保证对象活到 run 结束。指定 .mp4 输出时使用 [Mp4Writer](../recording/Mp4Writer.cpp)。分段参数 V1_SEGMENT_SECONDS 和异常中断后的提取步骤见 [MP4 录像与恢复](MP4.zh-CN.md)。

**优化判断**　30 fps 每帧约 33.3 ms。若录像持续拒帧，先比较串行的缩放、编码、写入平均耗时与帧周期，再看各项 p95 找突发抖动。不能把不同线程的分位数直接相加。写入慢可换存储做对照，编码慢可降低录像输出尺寸并计入新增缩放成本。持续吞吐不足时加队列只能延迟出现问题。

### 推流和服务端

[NetworkBranch.cpp](../network/NetworkBranch.cpp) 负责从 NV12 到第二路 H.264，[FFmpegStreamOutput.cpp](../network/FFmpegStreamOutput.cpp) 负责协议封装和发布，[MediaMTX 配置](../deploy/mediamtx.yml) 决定服务端访问条件。

- network.accepted 为零，先查 V1_FFMPEG 编译选项和两个 URL。地址都空时不会启动线程。出现 Network branch stopped 时查 substreamLoop 的编码器、头信息和 stream.open。分支停止后需要排除根因并重启应用。
- encoded 增长但 sent 不增长，按协议查 Publisher::run、connect、send、URL 协议、服务端发布权限和路径。连接或发送失败等待约 3 秒，再清积压并等关键帧。sent 增长仍黑屏时查播放器拉流路径、SPS/PPS、IDR 和时间戳。区分开发板本机地址与远端客户端地址。
- 仅一个协议 discarded 增长，先单独运行该协议。enqueue 溢出、重连清队列和停止时剩余包都会影响计数。要缩短恢复时间，可在 NetworkConfig::encoder 调短 GOP，比较恢复时间、峰值带宽与画质。当前 GOP 等于配置 fps，实际编码变慢时关键帧墙钟间隔也会变长。
- [NetworkBranchTest](../tests/NetworkBranchTest.cpp) 验证模拟分支。板端另做断服恢复测试，记录服务恢复到首个可解码画面的时间，确认本地文件连续。详见[推流说明](FFmpeg.md)。

### AI 调度、模型、后处理与画框

| 观察 | 改动入口 | 验证方法 |
|---|---|---|
| 探针通过，真模型加载失败 | [RknnModel.cpp](../ai/RknnModel.cpp) 的 Model::init 查运行库、核心绑定、输入输出属性。要求静态 batch 1 三通道，单输出 [1,4+类别数,N] 或 6/9 个 DFL 输出 | 打印每个 tensor 的 dims、fmt、元素数，对照导出结果。新布局需增加匹配的解码分支 |
| ai.replaced 高 | [InferencePool.cpp](../ai/InferencePool.cpp) 的 submit 和 run。先分段计时 prepareRgb、RKNN 调用、取输出与解码 | 对比 1、2、3 个 worker 的 completed/s、结果年龄和内存。当前模型只绑定核心 0～2，第四个 worker 会抛异常 |
| completed 增长但 count=0 | [Yolo.cpp](../ai/Yolo.cpp) 的 prepareRgb、decodeYolo、decodeDfl。先查 NV12 转 RGB、填边、通道顺序及类别分数。当前置信度门限 0.25，DFL 还可能先筛辅助分数 | 固定一张有已知目标的输入，对照预处理像素、最高分、筛选前后数量。统一修改各路径门限 |
| 框偏移或重复 | 查 appendBox 的缩放和填边逆变换、overlaps 与 suppress。当前 IoU 阈值 0.45 | 用非正方形图、贴边目标和不同类别重叠框回归 [YoloTest](../tests/YoloTest.cpp) 与 [DflTest](../tests/DflTest.cpp) |
| 打印有框，视频偶尔没有 | [AiBranch.cpp](../ai/AiBranch.cpp) 的 attach、report 与 latest。画框默认 200 ms，打印默认 2000 ms，均从提交时间起算 | 若结果耗时 350 ms，可能打印但画不上。记录提交到取结果的年龄，优先降耗时。放宽上限后检查运动拖影 |
| 框颜色错误或遮挡 | [Overlay.cpp](../ai/Overlay.cpp) 的 overlay、drawLabel 和 strip。保持原图只读，检查 Y 与 UV 写入、偶数边界和裁剪 | 开关标注对比相同输入，核实两路画面和原图未被污染 |

推理完成顺序可能不同于提交顺序。结果用 ticket 防止旧任务覆盖新任务。report 只打印最新且未打印的结果，因此日志行数不能代替完成数。模型模式下 finish 要求至少一次成功推理，空检测框也算成功。改调度后运行 [InferencePoolTest](../tests/InferencePoolTest.cpp) 和 [AiBranchTest 两种构建](../tests/AiBranchTest.cpp)，再按 [AI 说明](AI.md) 上板验证。

## 4. 三个常见修改，按影响范围动手

### 只把录像分辨率改成 720p

在采集已设为 1920×1080 的前提下，可先在 loadConfig 返回前试验以下一行。

~~~cpp
config.recording.outputSize = RecordingConfig::Size{1280, 720};
~~~

这会触发 recordFrames 的 resizeNV12，网络和 AI 继续接收 1080p。长期使用时将宽高作为成对可选项解析，拒绝缺一项、非正数、奇数和超出编码器支持的尺寸。检查录像解码尺寸、直播尺寸、rga.resize.n、录像拒帧率。若源为默认 640×480，这个设置会放大且改变宽高比，需先选定裁剪或补边策略。

### 只让直播带框，录像保留原图

在 processLoop 中保留 network.submit(outputFrame) 和 Framefeedback(shared, config.camera)，把 recording->submit(outputFrame) 改为 recording->submit(shared)。随后在仅录像或网络未启用时跳过无用的 overlay，避免额外借帧。给 VideoPipelineTest 增加可辨认的模拟标注像素，断言网络拿副本、录像和 AI 拿原图，关闭标注时三者一致。两路持有不同缓冲时要重测 pool.peak_used。

### 希望推流失败也让进程返回失败

先区分“启动失败”“期间短暂断线”“一次也没发送成功”。当前网络异常记录后隔离，监控仅看退出码会漏报。若需求是至少一次发送成功，给每个已配置的 Publisher 保存独立成功标志，在线程退出后汇总到显式 finish，再经 NetworkBranch 和 run 返回 main。不能依赖可关闭的 V1_STATS。保留析构兜底，测试无配置、单路成功、双路部分失败、短暂断线恢复以及停止前未遇到 IDR 的情况。

## 5. 如何证明优化有效

[PipelineStats.cpp](../core/PipelineStats.cpp) 每 5 秒向 stderr 打印累计快照，正常析构输出 final。fps 为累计次数除以运行秒数，cpu_pct 可以超过 100%，p95_us、p99_us 为直方图估算值。capture.read 包含等帧时间。若要定位最近 5 秒的变化，取相邻计数差除以时间差，不能相减两个 p95。增加指标时同时修改 [统计定义](../core/PipelineStats.hpp)、采样点、JSON 输出和 [PipelineStatsTest](../tests/PipelineStatsTest.cpp)。

| 目标 | 建议计算或测量 | 同时检查 |
|---|---|---|
| 录像更连续 | rejected / (accepted + rejected)，使用 recording 下的计数 | capture.replaced、公共借帧失败、完整解码帧数 |
| 直播更新更快 | network.replaced / network.accepted，另测实景时钟到播放器显示的差值 | 各协议 errors、discarded、恢复时间 |
| AI 更及时 | ai.replaced / ai.accepted，另记结果使用时刻减 submitted | completed、failed、误检漏检和画框偏差 |
| 降内存 | peak_rss_kib、pool.bytes、peak_used | misses、fallback、各路吞吐 |

分母为零时标记为无样本。上述比例只描述各自阶段。要测端到端延迟，可给 CameraFrame 加单调时钟时间戳，在 readFrame 取帧时记录，沿 swap、转换、标注、缩放显式传递，再在写入和发送处采样。编码器可能缓冲输出，需按帧标识关联包。采集到发送的时间仍不包含播放器缓冲。

**回归命令**　在项目根目录的 Linux 或 WSL 执行。

~~~bash
cmake -S . -B build/maintenance-tests -DV1_BUILD_APP=OFF -DBUILD_TESTING=ON
cmake --build build/maintenance-tests -j4
(cd build/maintenance-tests && ctest --output-on-failure)
~~~

板上每组固定设备、输入、帧数和分支，单次只改一项，建议各跑三次。每个 stderr 文件仅保存一次完整运行，复制回项目后用以下命令比较。

~~~bash
python3 benchmarks/compare_pipeline.py before.log after.log
~~~

比较前后必须有相同统计字段。若新增指标，先用新统计代码重跑旧算法。更多说明见[统计文档](PipelineStats.md)和[内存池基准](../benchmarks/README.md)。微基准只能说明局部成本。最终保留改动前，复测正常停机、摄像头无数据、写入失败、网络中断恢复和模型无结果，并记录设备、提交版本、参数、指标及样例画面。
