# PipelineStats 性能统计

默认关闭。设置 V1_STATS=1 后，应用增加一个报告线程，每隔约 5 秒向标准错误输出一行以 PipelineStats 加空格开头的 JSON。正常结束、响应 SIGINT/SIGTERM 并退出、以及 C++ 异常展开时，报告线程都会在分支退出后输出 final=true。强制终止或崩溃可能没有最终报告。

## 记录和比较

在板端分别运行基线和优化后的程序。以下文件名应使用新的输出路径，避免覆盖旧录像。

~~~bash
V1_STATS=1 ./app /dev/video0 baseline.h264 1800 2>before.log
V1_STATS=1 ./app /dev/video0 optimized.h264 1800 2>after.log
~~~

将日志放到开发机，在项目根目录比较最终统计。

~~~bash
python3 benchmarks/compare_pipeline.py before.log after.log
~~~

脚本按（优化后 / 优化前 − 1）显示相对变化。两边均为零的项省略，基线为零时显示 n/a。每个文件只放一次运行。请先核对退出状态、失败数和实际处理帧数，再比较耗时。相同的命令行帧数限制在录像关闭时按公共分发帧数计算，录像开启时按录像入队成功帧数计算。不要混用两种模式作为对照。

固定同一板卡、输入画面、分辨率、编译选项、模型、输出分支和散热条件。两组都打开统计，交替运行多轮。统计本身包括读时钟、原子计数和报告线程的开销。

## 统计口径

累计窗口从创建统计对象开始，包含设备和模型启动、运行、排空及分支销毁。fps 均为对应成功次数除以累计秒数，不能作为最近 5 秒的瞬时值。周期快照按字段读取，各线程可能仍在更新，最终报告适合核对总量。延迟的 n 表示返回的调用次数，异常抛出不进入分布。mean_us 是平均微秒数，p95_us 和 p99_us 是固定直方图桶上界估算值，前 16 微秒按 1 微秒分桶，此后每翻倍分 8 桶，超长样本落入最后一桶。

| 字段 | 含义 |
|---|---|
| elapsed_s / cpu_pct / peak_rss_kib | 运行秒数、进程 CPU 时间占比（单核满载为 100%，多线程可超过 100%）、Linux 进程峰值常驻内存，单位 KiB |
| capture | frames 为有效原始帧成功入队数，replaced 为覆盖旧帧次数，empty_reads 为空读取。read 包括等待摄像头和复制时间，含停止前最后一次返回 |
| pool | NV12 槽数 capacity、预分配像素字节 bytes、同时借出峰值 peak_used、借出次数 acquired、申请失败 misses、损坏缓冲区恢复申请 reallocations。包括标注借帧，不含 YUYV 申请和共享指针控制块 |
| rga | frames 为成功转换帧数，convert 和 resize 为格式转换与录像缩放调用耗时，failures 为二者返回失败的次数 |
| recording | accepted/rejected 为入队成功与拒绝，encoded 为编码调用成功次数，fps 按 encoded 计算。packets/bytes 为所有输出均接受的非空数据批次与字节数，含尾包、不含启动头，不表示磁盘落盘。encode/write 为编码和同步输出耗时。failures 为失败的录像会话数 |
| network | accepted/replaced 为入队与淘汰旧帧，encoded/fps 按网络编码成功统计，encode 为编码耗时。failures 为分支异常或尾包失败次数 |
| network.rtsp / network.rtmp | sent 为 FFmpeg 发送调用成功次数，未验证客户端接收。connections 为成功建立发布次数，含首次。errors 为连接或发送返回失败次数。discarded 包括队满清空、等待 IDR、重试清空和停止时的待发包 |
| ai | accepted/replaced/rejected 为任务提交、覆盖和拒绝次数，completed/failed 为成功和异常任务数，fps 按完成数计算。inference 包含检测器预处理、模型运行和后处理，不含等待。overlay 为有检测框时的标注耗时，overlays 表示产生新标注帧，fallback 表示标注未获得缓冲区而返回原帧 |

计数为零可能表示关闭了对应分支。各层丢弃次数不能直接相加推导摄像头丢帧。网络重试、录像缓冲、AI 滞后及多个分支处理同一帧都会影响解读。实现见 [PipelineStats.hpp](../core/PipelineStats.hpp) 和 [PipelineStats.cpp](../core/PipelineStats.cpp)。
