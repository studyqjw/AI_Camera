#include "core/FramePool.hpp"
#include <condition_variable>
#include <mutex>
#include "core/PipelineStats.hpp"
#include <stdexcept>
#include <vector>

struct FramePool::State {
    State(std::size_t count, std::size_t bytes) : frameSize(bytes), frames(count)
    {
        idle.reserve(count);
        for (auto& frame : frames) {
            frame.data.reset(new uint8_t[bytes]);
            frame.size = bytes;
            idle.push_back(&frame);
        }
    }

    void recycle(CameraFrame* frame) noexcept
    {
        {
            std::lock_guard lock(mutex);
            idle.push_back(frame); // 已预留全部槽位，归还时无需扩容
        }
        ready.notify_one();
    }

    const std::size_t frameSize;
    std::vector<CameraFrame> frames; // 初始化后不再改变长度，地址稳定
    std::vector<CameraFrame*> idle;
    std::mutex mutex;
    std::condition_variable ready;
};

FramePool::FramePool(std::size_t count, std::size_t frameSize, PipelineStats* stats) : stats(stats)
{
    if (!count || !frameSize)
        throw std::invalid_argument("FramePool requires positive count and frame size");
    state = std::make_shared<State>(count, frameSize);
    if (stats) {
        stats->pool.capacity.set(count);
        stats->pool.bytes.set(count * frameSize);
    }
}

WritableFrame FramePool::acquire(std::chrono::milliseconds timeout)
{
    CameraFrame* slot;
    {
        std::unique_lock lock(state->mutex);
        if (state->idle.empty() &&
            (timeout.count() <= 0 || !state->ready.wait_for(lock, timeout,
                [this] { return !state->idle.empty(); })))
        {
            if (stats) stats->pool.misses.add();
            return {};
        }
        slot = state->idle.back();
        state->idle.pop_back();
        if (stats) {
            stats->pool.acquired.add();
            const auto used = state->frames.size() - state->idle.size();
            if (used > stats->pool.peak.get()) stats->pool.peak.set(used);
        }
    }

    // 删除器持有独立状态，允许借出的帧比 FramePool 对象活得更久。
    // 锁外构造，控制块分配失败时 shared_ptr 也能安全调用删除器。
    WritableFrame frame(slot, [owner = state](CameraFrame* p) noexcept {
        owner->recycle(p);
    });
    // RGA 失败路径可能清空目标帧，下一次借出时恢复其存储。
    if (!frame->data || frame->size != state->frameSize) {
        if (stats) stats->pool.reallocations.add();
        frame->data.reset(new uint8_t[state->frameSize]);
        frame->size = state->frameSize;
    }
    frame->sequence = 0;
    return frame;
}

std::size_t FramePool::available() const
{
    std::lock_guard lock(state->mutex);
    return state->idle.size();
}
