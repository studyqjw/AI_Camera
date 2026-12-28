# V1 摄像头录像与推流架构

遇到具体故障或准备改代码时，先看[按症状定位、修改与验收](Maintenance.zh-CN.md)。

从 [main.cpp](../main.cpp) 进入程序，沿 [VideoPipeline.cpp](../pipeline/VideoPipeline.cpp) 的 processLoop 和 [RecordingBranch.cpp](../recording/RecordingBranch.cpp) 的 recordFrames 阅读，就能看到一帧图像如何变成文件和网络视频。以下以当前模块目录和根目录 构建入口为准，参数是配置目标，未在开发板实测。

## 1　视频从哪里来，到哪里去

```mermaid
flowchart TD
 A["采集线程 · V4L2_Camera"] --> B["RawFrameQueue · 最多 5 帧"]
 B -->|YUYV 经 RGA 转换| C["池中原始 NV12"]
 B -->|原生 NV12 交换缓冲| C
 C --> O["可选标注副本或原帧"]
 O --> D["录像队列 · 最多 5 帧 → 录像线程按需缩放"]
 D --> E["主路 MPP · H.264"]
 E --> F["OutputSession → VideoWriter → test.h264"]
 C --> T["AiBranch → InferencePool"]
 O -.共享原尺寸 NV12.-> G["可选网络队列 · 最多 5 帧"]
 G --> H["子码流线程 · 直接编码原尺寸 NV12"]
 H --> I["独立 MPP · H.264"]
 I --> J["FFmpegStreamOutput"]
 J --> K["RTSP 发布线程 · TCP"]
 J --> L["RTMP 发布线程 · FLV"]
```

公共处理线程统一得到 NV12 后分发共享引用。AI 读取原帧，录像和网络共享输出帧。异步消费者保留引用直至读取完成。最后一个引用释放后，FramePool 自动回收缓冲区。MPP 编码仍有内部复制。默认池预留 17 帧，按录像、网络各 5 个等待和 1 个在用槽位、AI 的 3 个工作和 1 个等待槽位，以及 1 个公共写入槽位计算。640×480 约占 7.47 MiB，3840×2160 约占 202 MiB。公共借帧失败会跳过当前帧，额外借标注帧失败则回退到原帧。

| 当前配置 | 本地录像 | 网络子码流 |
|---|---|---|
| 启用方式 | main 注册文件输出 | 编译支持并提供至少一个地址 |
| 输出尺寸 | 640 × 480 | 640 × 480，跟随采集尺寸 |
| 帧率与目标码率 | 30 fps，4 Mbps | 30 fps，4 Mbps |
| GOP（关键帧间隔配置） | 60 帧，约 2 秒 | 30 帧，约 1 秒 |
| 交付形式 | H.264 裸流 | RTSP、RTMP 或两者 |

## 2　跟着一帧图像读源码

| 位置 | 具体实现 | 设计作用 |
|---|---|---|
| [main.cpp](../main.cpp) | 调用 loadConfig，注册停止信号，按配置创建录像和推理模块 | 命令行和环境变量在启动时读取一次 |
| [AiBranch.cpp](../ai/AiBranch.cpp) | 按配置启动模型或探针，通过 attach 注册原始帧推理和可选标注回调 | 在流水线退出后调用 finish，等待推理完成、报告最后的检测结果与统计。模型模式下无成功推理则返回失败 |
| [AppConfig.hpp](../common/AppConfig.hpp) 与 [AppConfig.cpp](../common/AppConfig.cpp) | camera 管理设备、640 × 480 和 30 fps。recording 管理文件、码率、GOP 和可选输出尺寸。network 管理发布地址和独立码率。ai 管理模型、探针、标注、线程数及结果时效 | 录像默认跟随采集尺寸。网络始终使用采集尺寸，GOP 等于帧率。两路分别生成 EncoderConfig |
| [Camera.cpp](../camera/Camera.cpp) | V4L2_Camera 检查设备能力，设置格式与帧率，申请并映射驱动缓冲区。poll 等待后取出缓冲，复制有效像素并归还缓冲 | 去掉行尾填充，让下游在驱动复用缓冲时仍有独立数据 |
| [CameraFrame.hpp](../common/CameraFrame.hpp) | WritableFrame 用于填充像素，SharedFrame 用于只读分发 | 两者共享同一帧的生命周期，转换时无需复制像素 |
| [FrameQueues.hpp](../core/FrameQueues.hpp) 与 [BoundedQueue.hpp](../core/BoundedQueue.hpp) | push 移入，pop 用条件变量等待，close 唤醒等待者。互斥锁保护队列 | 三个队列各容纳 5 帧。队满时采集和推流淘汰最老帧，录像拒绝新帧 |
| [VideoPipeline.cpp](../pipeline/VideoPipeline.cpp) | run 在调用线程执行 processLoop，启动采集线程，按需创建 RecordingBranch 并提交共享帧 | 统一控制模块顺序、帧数上限、退出与异常传递 |
| [RgaProcessor.cpp](../hardware/RgaProcessor.cpp) | 检查尺寸和字节数，用 imcvtcolor 转换像素格式，用 imresize 线性缩放，复用目标内存 | 让 MPP 收到 NV12。主路尺寸相同时跳过缩放 |
| [MppEncoder.cpp](../hardware/MppEncoder.cpp) | 创建 AVC 编码器，配置 CBR 目标码率、帧率和 GOP。把 Y、UV 数据复制到对齐的 MPP 缓冲区，按帧序号生成时间戳 | 把原始像素压成 H.264。getHeader 取解码参数 SPS/PPS，flush 取出尚未输出的数据 |
| [RecordingBranch.cpp](../recording/RecordingBranch.cpp) | 独立管理录像队列和线程，首帧到达后初始化编码器并打开输出 | 按需缩放、编码、排空尾包并向流水线报告错误 |
| [VideoOutput.hpp](../common/VideoOutput.hpp) 与 [VideoWriter.cpp](../recording/VideoWriter.cpp) | OutputSession 对注册的输出依次执行 open、write，最后逆序 close。文件端先写 SPS/PPS，再追加编码包 | 主路可注册多个同步输出。当前只注册文件，打开同名文件会覆盖原内容 |
| [NetworkBranch.cpp](../network/NetworkBranch.cpp) | 读取地址，将共享帧放入独立队列，后台线程直接调用第二个 MPP 编码器 | 持有共享引用期间缓冲区不会被复用 |
| [FFmpegStreamOutput.cpp](../network/FFmpegStreamOutput.cpp) | 识别 IDR 关键帧，生成递增时间戳，用 FFmpeg 封装并发送已有 H.264 包 | RTSP 走 TCP，RTMP 使用 FLV。每个地址独立重连 |

**一帧的大小为什么会变化？** 640 × 480 的 YUYV 每像素平均 2 字节，共 614,400 字节。NV12 将亮度 Y 与交错色度 UV 分开存放，色度采样减少，合计 460,800 字节。网络分支直接读取该帧。以上都是紧密排列的原始像素大小，H.264 压缩后的每帧长度随画面变化。

## 3　线程怎样协作和停止

```mermaid
sequenceDiagram
 participant M as 主线程（公共处理）
 participant C as 采集线程
 participant Q as 原始帧队列
 participant R as 录像线程
 participant N as 可选网络分支
 M->>C: 启动 captureLoop
 M->>R: 创建 RecordingBranch 并启动 recordLoop
 loop 逐帧处理
 C->>Q: 移入 NV12 或 YUYV
 Q->>M: 取最早保留的帧
 M->>M: 借帧并交换 NV12 缓冲或转换 YUYV，按需生成标注副本
 opt 已启用推流
 M->>N: 提交共享引用，异步处理
 end
 M->>M: 调用已注册的共享帧回调
 M->>R: 启用录像时提交共享帧
 R->>R: 按需缩放、编码、写入
 end
 M->>C: 达到帧数上限时设置 done
 C->>Q: 关闭队列并唤醒等待者
 R->>R: 正常结束时排空编码器并关闭文件
 M->>M: 等待两线程结束，检查异常和结果
```

- **处理赶不上采集**　采集与网络队列满时淘汰最老帧。录像队列满时拒绝新帧，其他分支继续接收。日志 Submitted frames 统计主路成功提交并通过输出检查的帧数，不能据此推断摄像头实际采集总数。
- **网络变慢或断开**　每个发布队列已有 15 帧时，再入队会清空积压并等待可独立解码的 IDR 帧。连接或发送失败后等待约 3 秒，清队列并等新 IDR 再连接。子线程处理异常会停掉网络分支，本地录像可继续。
- **摄像头无数据**　单次读取等待 500 毫秒，连续 5 秒无有效帧触发异常。采集线程关闭队列，主线程等待工作线程结束后重新抛出异常。
- **主动停止**　Ctrl+C 或 SIGTERM 设置停止标志，采集端关闭队列，录像端可继续处理剩余帧。若先达到帧数上限，公共线程停止分发，录像端排空已接收的帧。正常结束会排空主编码器并关闭文件，网络发布队列不保证全部发完。

## 4　构建、部署与扩展

[CMakeLists.txt](../CMakeLists.txt) 统一定义 app、video_common 和 detection。应用与测试复用公共库，FFmpeg 和 RKNN 按选项启用。依赖默认从 third_party 读取。build/arm64 用于交叉编译，build/tests 用于本机测试。切换工具链或迁移机器时请使用全新的构建目录。

[FFmpeg.cmake](../cmake/FFmpeg.cmake) 负责链接 avformat、avcodec、avutil。[部署入口](../CMakeLists.txt) 首次配置默认开启 V1_FFMPEG，仅录像可用 -DV1_FFMPEG=OFF。即使编译开启，两个地址都为空时也不会启动网络线程。[构建脚本](../deploy/build-ffmpeg.sh) 用于准备 FFmpeg，[下载脚本](../deploy/get-mediamtx.sh) 用于获取独立的 MediaMTX 服务。

在开发板已启动 MediaMTX 且 app 已构建的前提下，可按下例同时录像和推流。输出文件名应选用可覆盖的路径。

```bash
export V1_RTSP_URL=rtsp://127.0.0.1:8554/live/camera
export V1_RTMP_URL=rtmp://127.0.0.1:1935/live/rtmp
./app /dev/video0 test.h264 0
```

[mediamtx.yml](../deploy/mediamtx.yml) 允许本机发布，允许本机及 192.168.137.0/24 网段读取。局域网播放器将上述地址中的 127.0.0.1 换为开发板 IP。app 负责发布，MediaMTX 负责接收并向播放器分发。

**运行开关**　默认启用录像。设置 V1_RECORD=0 可跳过文件输出和录像线程。启用录像时帧数上限按录像入队成功数计算，关闭时按公共分发数计算。录像写入或编码失败仍会停止整条流水线。设置 V1_AI_PROBE=1 可通过 setFrameHandler 接入三线程空检测器，验证共享帧交付。设置 V1_AI_MODEL 可启用 [RKNN 检测](AI.md)，回调读取最新结果并提交共享帧。尚未接入本地预览。

```bash
V1_RECORD=0 V1_AI_PROBE=1 ./app /dev/video0 unused.h264 300
```

## 5　本地测试

在项目根目录执行以下命令。测试使用模拟硬件和 third_party/mpp/inc 头文件，无需链接板端库。Windows 使用 MinGW 时，在配置命令末尾添加 `-G "MinGW Makefiles"`。

```bash
cmake -S . -B build/tests -DV1_BUILD_APP=OFF -DBUILD_TESTING=ON
cmake --build build/tests --parallel
(cd build/tests && ctest --output-on-failure)
```

启用 V1_STATS=1 可记录各分支累计性能数据，参见 [PipelineStats 统计与对比](PipelineStats.md)。
