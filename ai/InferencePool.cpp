#include "ai/InferencePool.hpp"
#include <cstring>
#include "core/PipelineStats.hpp"
#include <iostream>
#include <stdexcept>
#include <utility>

namespace ai {
InferencePool::InferencePool(unsigned workers, const Factory& factory, PipelineStats* metrics)
    : metrics(metrics)
{
    if (!workers || !factory)
        throw std::invalid_argument("Missing AI workers or factory");
    try {
        threads.reserve(workers);
        for (unsigned i = 0; i < workers; ++i) {
            auto detector = factory(i);
            if (!detector)
                throw std::invalid_argument("Empty detector");
            threads.emplace_back(&InferencePool::run, this, std::move(detector));
        }
    } catch (...) {
        stop();
        throw;
    }
}

InferencePool::~InferencePool() 
{ 
    stop(); 
}

bool InferencePool::submit(const CameraFrame& frame, const CameraConfig& config)
{
    const int w = config.width, h = config.height;
    if (!frame.data || w <= 0 || h <= 0 || w % 2 || h % 2 ||
        frame.size != uint64_t(w) * h * 3 / 2)
        return false;

    // 兼容不持有池化帧的调用者。
    auto copy = std::make_shared<CameraFrame>();
    copy->data = std::make_unique<uint8_t[]>(frame.size);
    copy->size = frame.size;
    copy->sequence = frame.sequence;
    std::memcpy(copy->data.get(), frame.data.get(), frame.size);
    return submit(std::move(copy), config);
}

bool InferencePool::submit(FramePool::SharedFrame frame, const CameraConfig& config)
{
    const int w = config.width, h = config.height;
    if (!frame || !frame->data || w <= 0 || h <= 0 || w % 2 || h % 2 ||
        frame->size != uint64_t(w) * h * 3 / 2)
        return false;
    Input task{std::move(frame), w, h, 0, Clock::now()};
    {
        std::lock_guard lock(mutex);
        if (stopping)
            return false;
        task.ticket = ++counters.accepted;
        if (metrics) metrics->ai.accepted.add();
        if (pending) {
            ++counters.replaced;
            if (metrics) metrics->ai.replaced.add();
        }
        pending = std::move(task);
    }
    ready.notify_one();
    return true;
}

void InferencePool::run(Detector detector)
{
    for (;;) {
        std::unique_lock lock(mutex);
        ready.wait(lock, [this] { return stopping || pending.has_value(); });
        if (!pending)
            return;
        auto task = std::move(*pending);
        pending.reset();
        lock.unlock();
        try {
            auto next = std::make_shared<Result>(Result{
                task.nv12->sequence, task.ticket, task.submitted,
                timed(metrics ? &metrics->ai.inference : nullptr, [&] { return detector(task); })});
            lock.lock();
            ++counters.completed;
            if (metrics) metrics->ai.completed.add();
            // 使用内部提交顺序，避免摄像头序号回绕和多线程乱序。
            if (!result || next->ticket > result->ticket)
                result = std::move(next);
        } catch (const std::exception& e) {
            lock.lock();
            if (metrics) metrics->ai.failed.add();
            if (++counters.failed == 1)
                std::cerr << "AI inference failed: " << e.what() << '\n';
        } catch (...) {
            lock.lock();
            ++counters.failed;
            if (metrics) metrics->ai.failed.add();
        }
    }
}

std::shared_ptr<const Result> InferencePool::latest(std::chrono::milliseconds age) const
{
    std::lock_guard lock(mutex);
    return result && Clock::now() - result->submitted <= age ? result : nullptr;
}

Stats InferencePool::stats() const
{
    std::lock_guard lock(mutex);
    return counters;
}

void InferencePool::stop()
{
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    ready.notify_all();
    for (auto& thread : threads)
        if (thread.joinable())
            thread.join();
}
}
