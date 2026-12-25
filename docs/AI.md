# RK3588 上的 YOLOv8 检测

默认关闭 RKNN。仅设置 V1_AI_PROBE=1 时沿用空检测器。V1_AI_MODEL 非空时优先加载指定模型，未编译 RKNN 或初始化失败会直接报错退出。

## 模型要求

- 目标平台 RK3588，静态批量 1，三通道 RGB 输入。应用提交 NHWC uint8，范围 0 到 255，模型转换时应包含所需归一化。
- 自动识别 [Rockchip Model Zoo YOLOv8](https://github.com/airockchip/rknn_model_zoo/blob/main/examples/yolov8/cpp/postprocess.cc) 的 6 或 9 个输出。输入宽高为 32 的倍数。按步长 8、16、32 分组，每组依次为 DFL 回归、类别概率、可选的类别分数和。支持 NCHW 和 NHWC。640×640 输入对应 80×80、40×40、20×20 三种网格。典型回归通道为 64，类别数由模型推断。通过 RKNN 的 want_float 读取浮点结果，量化输出由运行库转换。
- 也支持单个已解码输出 [1, 4 + 类别数, 候选数]，例如 [1, 84, 8400]。前四行是输入像素坐标 cx、cy、w、h，随后是类别概率。无独立 objectness，无内置 NMS。转置输出和端到端 NMS 格式需另配解码器。形状检查不能判断坐标单位和类别语义。
- CPU 按 BT.601 视频范围转换 NV12，最近邻等比例缩放，边缘填充 114。置信度下限 0.25，同类 NMS 的 IoU 阈值 0.45，最多保留 300 个框。

## 编译与运行

按 [部署说明](FFmpeg.md) 准备 MPP 和 RGA。将 [Rockchip Linux SDK](https://github.com/airockchip/rknn-toolkit2/tree/master/rknpu2/runtime/Linux/librknn_api) 中的 include 和 aarch64 放在 third_party/librknn_api 下，或用 RKNN_INCLUDE 和 RKNN_LIB 显式指定头文件目录和目标库文件。交叉编译示例关闭推流，需要推流时启用 V1_FFMPEG 并准备 FFmpeg。

~~~bash
cmake -S . -B build/ai -DCMAKE_TOOLCHAIN_FILE="$PWD/aarch64-toolchain.cmake" \
    -DV1_RKNN=ON -DV1_FFMPEG=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/ai --parallel
~~~

将 app、所需动态库（含匹配驱动的 librknnrt.so，放在 app 同级 lib/ 或系统库路径）和模型部署到开发板。在 app 目录运行，替换实际模型路径。

~~~bash
V1_RECORD=0 V1_AI_MODEL=./yolov8.rknn ./app /dev/video0 unused.h264 300
~~~

去掉 V1_RECORD=0 可同时录像。三个工作线程各自加载模型并绑定核心 0、1、2，需为三个上下文预留内存。等待队列保留最新任务。标准输出按采集序号打印最近两秒内的新结果，可能跳帧，末尾再读取一次。xyxy 为原图像素边界，右下角不包含在框内。终端结果与实际绘框使用不同的时效限制。标准输出由分发线程写入，避免连接缓慢的输出端。

退出时检查 completed 和 failed。所有推理均未完成时程序返回失败。单次失败不会停止录像，首次异常写入标准错误。


## 同时录像与推流

编译时同时开启 V1_RKNN 和 V1_FFMPEG。先启动 MediaMTX，再在板端执行以下命令。按实际位置修改模型路径和发布地址。

~~~bash
V1_AI_MODEL=./yolov8.rknn V1_RECORD=1 V1_AI_OVERLAY=1 \
V1_RTSP_URL=rtsp://127.0.0.1:8554/live ./app /dev/video0 detected.h264 300
~~~

加载模型后默认绘制绿色矩形。设置 V1_AI_OVERLAY=0 可保留推理并输出无标注视频。RTMP 与 RTSP 共用相同的子码流。

分发线程在送往两路编码器之前读取最近一次结果，以原始帧提交时间为准，超过 200 毫秒不绘制。为了避免阻塞采集，不等待当前帧推理，因此快速运动时框可能滞后。如果推理延时持续超过 200 毫秒，终端可能有检测结果而视频无框。无检测框或帧池没有空闲槽时直接输出原图。

有框时只复制一次 NV12 数据，按 2×2 色度块对齐边界，绘制 4 像素宽的边框。推流使用采集尺寸，保留类别和置信度标签的原始像素。AI 始终接收未绘框的原始帧。
