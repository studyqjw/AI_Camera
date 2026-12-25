#pragma once

#include "core/BoundedQueue.hpp"
#include "common/CameraFrame.hpp"
#include <cstddef>
#include <utility>

inline constexpr std::size_t RawQueueCapacity = 5;
inline constexpr std::size_t SharedQueueCapacity = 5;

using RawFrameQueue = BoundedQueue<CameraFrame, RawQueueCapacity>;

// 保留共享帧接口：拒绝空指针，关闭且排空后返回空指针。
class SharedFrameQueue
{
    using Queue = BoundedQueue<SharedFrame, SharedQueueCapacity>;

public:
    using Full = Queue::Full;
    static constexpr auto capacity = Queue::capacity;

    bool push(SharedFrame frame, Full policy, bool* replaced = nullptr)
    {
        if (replaced) *replaced = false;
        return frame && queue.push(std::move(frame), policy, replaced);
    }

    SharedFrame pop()
    {
        return queue.pop().value_or(nullptr);
    }

    void close() { queue.close(); }

private:
    Queue queue;
};
