#pragma once
class PipelineStats;
#include "common/CameraFrame.hpp"
#include <chrono>
#include <cstddef>
#include <memory>

// 固定容量。生产者独占写入，分发后所有消费者只读像素。
// 每个异步消费者须持有自己的 shared_ptr，直到硬件也完成读取。
class FramePool {
public:
    using Frame = std::shared_ptr<CameraFrame>;
    using SharedFrame = std::shared_ptr<const CameraFrame>;

    FramePool(std::size_t count, std::size_t frameSize, PipelineStats* stats = nullptr);
    FramePool(const FramePool&) = delete;
    FramePool& operator=(const FramePool&) = delete;

    // 默认不等待。池满或等待超时返回空指针，绝不覆盖使用中的帧。
    Frame acquire(std::chrono::milliseconds timeout = std::chrono::milliseconds{0});
    std::size_t available() const;

private:
    PipelineStats* stats;
    struct State;
    std::shared_ptr<State> state;
};
