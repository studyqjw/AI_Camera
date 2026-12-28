#include "pipeline/VideoPipeline.hpp"
#ifdef V1_FFMPEG
#include "network/NetworkBranch.hpp"
#endif
#include "camera/Camera.hpp"
#include "hardware/RgaProcessor.hpp"
#include "recording/RecordingBranch.hpp"
#include <optional>
#include "core/PipelineStats.hpp"

#include <chrono>
#include <exception>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

void VideoPipeline::addOutput(VideoOutput& output)
{
    if (std::find(
        outputs.begin(), 
        outputs.end(), 
        &output) == outputs.end())
    {
        outputs.push_back(&output);
    }
        
}

void VideoPipeline::setFrameHandler(FrameHandler handler)
{
    Framefeedback = std::move(handler);
}



bool VideoPipeline::run(const char* device, uint64_t limit,
                        const std::atomic<bool>& stopRequested)
{
    RunState state;
    //  1.创建图像采集线程
    std::thread capture(&VideoPipeline::captureLoop, this, std::ref(state),
                        device, std::cref(stopRequested));
    //  2.创建录像线程
    std::optional<RecordingBranch> recording;
    bool processed = false;
    std::exception_ptr error;
    try
    {
        //  1.如果本地编码输出的数据不为空，则创建录像线程
        if (!outputs.empty())
            recording.emplace(config.camera, config.recording, outputs, [&state] {
                state.done = true;
                state.queue.close();
            }, stats);
        //  2.主线程进行视频帧分发循环任务
        processed = processLoop(state, limit, recording ? &*recording : nullptr);
    }
    catch (...)
    {
        error = std::current_exception();
    }
    state.done = true;
    state.queue.close();
    bool recorded = true;
    if (recording)
    {
        try
        {
            recorded = recording->finish();
        }
        catch (...)
        {
            if (!error)
                error = std::current_exception();
        }
    }
    capture.join();
    if (error)
        std::rethrow_exception(error);
    if (state.captureError)
        std::rethrow_exception(state.captureError);
    return processed && recorded;
}


/*
    -图像采集线程函数
*/
void VideoPipeline::captureLoop(RunState& state, const char* device,
                                const std::atomic<bool>& stopRequested)
{
    try
    {
        V4L2_Camera camera(device, config.camera.format, config.camera);
        state.nativeNV12 = camera.get_format() == PixelFormat::NV12;
        camera.setCaptureBuffer(state.captureBuffer);
        using Clock = std::chrono::steady_clock;
        auto lastFrame = Clock::now();
        while (!state.done && !stopRequested)
        {
            auto raw = timed(stats ? &stats->capture.read : nullptr, [&] { return camera.readFrame(500); });
            if (state.done || stopRequested)
                break;
            if (!raw)
            {
                if (stats) stats->capture.emptyReads.add();
                if (Clock::now() - lastFrame >= std::chrono::seconds(5))
                    throw std::runtime_error("No valid camera frame for 5 seconds");
                continue;
            }
            lastFrame = Clock::now();
            const auto dequeuedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                lastFrame.time_since_epoch()).count();
            // 优先使用驱动的单调时钟时间戳，异常值或不支持时用出队时间。
            if (raw->capturedUs <= 0 || raw->capturedUs > dequeuedUs ||
                raw->capturedUs < dequeuedUs - 5000000)
                raw->capturedUs = dequeuedUs;
            raw->wallSeconds = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            bool replaced = false;
            if (!state.queue.push(std::move(*raw), RawFrameQueue::Full::ReplaceOldest, stats ? &replaced : nullptr))
                break;
            if (stats) {
                stats->capture.frames.add();
                if (replaced) stats->capture.replaced.add();
            }
        }
    }
    catch (...)
    {
        state.captureError = std::current_exception();
    }
    // 唤醒公共处理线程，允许其取完已入队的帧。
    state.queue.close();
}

bool VideoPipeline::processLoop(RunState& state, uint64_t limit, RecordingBranch* recording)
{
    if (config.camera.width <= 0 || config.camera.height <= 0 || config.camera.width % 2 || config.camera.height % 2)
        throw std::invalid_argument("Invalid NV12 dimensions");

    // 两个分支各 5 个等待槽 + 1 个在用帧，AI 3 个工作线程 + 1 个等待槽，另留写入槽。
    const size_t slots = 2 * (SharedFrameQueue::capacity + 1) + config.ai.workers + 2;

    //  创建图像帧数据池，占用的内存为 17 * 460800 Bytes ≈ 7.47 MiB
    FramePool pool(slots, size_t(config.camera.width) * config.camera.height * 3 / 2, stats);

    // 1.创建公共图像处理模块
    RgaProcessor rga;
#ifdef V1_FFMPEG
    NetworkBranch network(config.camera, config.network, stats);
#endif
    // 创建这些变量可以帮助我们后续分析系统性能
    uint64_t accepted = 0;  //  录像入队成功的帧数，关闭录像时为公共分发帧数
    uint64_t skipped = 0;   //  录像队列已满导致拒绝的帧数
    uint64_t exhausted = 0; //  内存池没有空闲缓冲区导致跳过的帧数
    while (!state.done)
    {
        //  1.从原始数据队列中取出数据
        auto raw = state.queue.pop();
        if (!raw || state.done)
            break;
        //  2.从内存池中申请一个缓冲区
        auto frame = pool.acquire();
        if (!frame)
        {
            state.captureBuffer.recycle(std::move(*raw));
            ++exhausted;
            continue;
        }
        //  3.对原始数据进行RGA转换为NV12
        if (state.nativeNV12) {
            if (!raw->data || raw->size != frame->size)
                throw std::runtime_error("Unexpected NV12 payload size");
            frame->data.swap(raw->data);
            frame->sequence = raw->sequence;
        } else {
            if (!timed(stats ? &stats->rga.convert : nullptr,
                       [&] { return rga.yuyvToNV12(*raw, *frame, config.camera); })) {
                if (stats) stats->rga.failures.add();
                throw std::runtime_error("YUYV conversion failed");
            }
            if (stats) stats->rga.frames.add();
        }

        // NV12 归还交换出的池缓冲，YUYV 归还已完成转换的源缓冲。
        frame->capturedUs = raw->capturedUs;
        frame->wallSeconds = raw->wallSeconds;
        state.captureBuffer.recycle(std::move(*raw));
        //  4.将可写帧转换为共享只读帧（只是从shared_ptr<CameraFrame> 转为shared_ptr<const CameraFrame>）
        SharedFrame shared = std::move(frame);
        auto outputFrame = overlay ? overlay(pool, shared, config.camera) : shared;
#ifdef V1_FFMPEG
        //  向网络线程提交图像
        network.submit(outputFrame);
#endif
        //  4.执行回调函数（取决于注册了什么回调函数）
        if (Framefeedback)
            Framefeedback(shared, config.camera);
        //  关闭录像时为公共分发帧数
        if (!recording || recording->submit(outputFrame))
            ++accepted;
        else
            ++skipped;
        if (limit && accepted >= limit)
            break;
    }
    state.done = true;
    if (recording)
        recording->close();
    if (skipped || exhausted)
        std::cerr << "Recording queue full: " << skipped << ", pool exhausted: " << exhausted << '\n';
    return accepted != 0;
}
