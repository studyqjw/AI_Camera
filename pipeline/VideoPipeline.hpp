#pragma once
#include "common/AppConfig.hpp"
#include "camera/CaptureBuffer.hpp"
#include "common/VideoOutput.hpp"
#include "core/FrameQueues.hpp"
#include "core/FramePool.hpp"
#include <atomic>
#include <exception>
#include <functional>
#include <utility>
#include <vector>

class RecordingBranch;

class VideoPipeline
{
public:
    explicit VideoPipeline(const AppConfig& config, PipelineStats* stats = nullptr) : config(config), stats(stats) {}

    // 在 run 前注册，输出对象必须存活至 run 返回。
    void addOutput(VideoOutput& output);

    // 公共处理线程调用。异步消费者保留共享引用，不得修改像素。
    using FrameHandler = std::function<void(SharedFrame, const CameraConfig&)>;
    void setFrameHandler(FrameHandler handler);
    using Overlay = std::function<SharedFrame(FramePool&, SharedFrame, const CameraConfig&)>;
    void setOverlay(Overlay fn) { overlay = std::move(fn); }

    // limit 为 0 时持续采集，收到停止请求后排空队列。
    bool run(const char* device, uint64_t limit, const std::atomic<bool>& stopRequested);

private:
    // 每次 run 创建新队列。异常和返回值只在对应线程 join 后读取。
    struct RunState
    {
        bool nativeNV12 = false; // Published by the first queue push.
        CaptureBuffer captureBuffer;
        RawFrameQueue queue;                   //  保存摄像头采集的 NV12 或 YUYV 图像
        std::atomic<bool> done{false};   //  结束标志
        std::exception_ptr captureError;   //  线程抛出的异常
    };
    // 摄像头采集线程
    void captureLoop(RunState& state, const char* device,
                     const std::atomic<bool>& stopRequested);
    
    bool processLoop(RunState& state, uint64_t limit, RecordingBranch* recording);

    AppConfig config;
    PipelineStats* stats;
    Overlay overlay;
    FrameHandler Framefeedback;
    std::vector<VideoOutput*> outputs;
};
