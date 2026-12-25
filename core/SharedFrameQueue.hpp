#pragma once

#include "core/BoundedQueue.hpp"
#include "core/FramePool.hpp"

// 保留共享帧接口：拒绝空指针，关闭且排空后返回空指针。
class SharedFrameQueue
{
    using Queue = BoundedQueue<FramePool::SharedFrame, 5>;

public:
    using Full = Queue::Full;
    static constexpr auto capacity = Queue::capacity;

    bool push(FramePool::SharedFrame frame, Full policy, bool* replaced = nullptr)
    {
        if (replaced) *replaced = false;
        return frame && queue.push(std::move(frame), policy, replaced);
    }

    FramePool::SharedFrame pop()
    {
        return queue.pop().value_or(nullptr);
    }

    void close() { queue.close(); }

private:
    Queue queue;
};
