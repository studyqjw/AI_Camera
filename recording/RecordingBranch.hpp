#pragma once

#include "common/AppConfig.hpp"
#include "core/FrameQueues.hpp"
#include "common/VideoOutput.hpp"
#include <exception>
#include <functional>
#include <thread>
#include <vector>

class PipelineStats;

class RecordingBranch
{
public:
    // 输出对象须存活到分支结束。请求停止的回调从录像线程调用，不得抛异常。
    RecordingBranch(const CameraConfig& camera, const RecordingConfig& recording, const std::vector<VideoOutput*>& outputs,
                    std::function<void()> requestStop, PipelineStats* stats = nullptr);
    ~RecordingBranch();

    // 满队列拒绝新帧，已入队的帧按顺序处理。
    bool submit(SharedFrame frame);
    void close();
    // 排空队列并等待录像线程结束，在调用线程重新抛出录像异常。
    bool finish();

private:
    void recordLoop();
    bool recordFrames();
    void join();

    CameraConfig camera;
    EncoderConfig config;
    RecordingConfig settings;
    std::vector<VideoOutput*> outputs;
    std::function<void()> requestStop;
    PipelineStats* stats;
    SharedFrameQueue queue;
    bool success = false;
    std::exception_ptr error;
    std::thread worker;
};
