#ifdef NDEBUG
#undef NDEBUG
#endif
#include "core/FrameQueue.hpp"
#include "core/SharedFrameQueue.hpp"
#include <cassert>
#include <future>

int main()
{
    FrameQueue capture;
    SharedFrameQueue recording, network;
    using Full = SharedFrameQueue::Full;
    for (uint32_t i = 1; i <= 6; ++i)
    {
        assert(capture.push(CameraFrame{nullptr, 0, i}));
        auto frame = std::make_shared<CameraFrame>();
        frame->sequence = i;
        assert(recording.push(frame, Full::Reject) == (i <= 5));
        assert(network.push(frame, Full::ReplaceOldest));
    }
    assert(capture.size() == 5);
    assert(!network.push(nullptr, Full::ReplaceOldest));
    capture.close();
    recording.close();
    network.close();
    assert(!capture.push(CameraFrame{}));
    assert(!network.push(std::make_shared<CameraFrame>(), Full::ReplaceOldest));
    for (uint32_t i = 1; i <= 5; ++i)
    {
        auto raw = capture.pop();
        auto saved = recording.pop();
        auto sent = network.pop();
        assert(raw && raw->sequence == i + 1);
        assert(saved && saved->sequence == i);
        assert(sent && sent->sequence == i + 1);
    }
    assert(capture.empty() && !capture.pop() && !recording.pop() && !network.pop());

    BoundedQueue<int, 1> queue;
    auto wait = [&] { return queue.pop(); };
    auto first = std::async(std::launch::async, wait);
    auto second = std::async(std::launch::async, wait);
    assert(queue.push(0));
    queue.close();
    queue.close();
    auto a = first.get();
    auto b = second.get();
    assert((a == 0 && !b) || (b == 0 && !a));
}
