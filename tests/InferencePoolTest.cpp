#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ai/InferencePool.hpp"
#include <cassert>
#include <future>
#include <stdexcept>

using namespace std::chrono_literals;
using Boxes = std::vector<ai::Detection>;

int main()
{
    CameraConfig cfg{};
    cfg.width = cfg.height = 2;
    CameraFrame frame{std::make_unique<uint8_t[]>(6), 6, UINT32_MAX};
    std::promise<void> started, release;
    ai::InferencePool pool(2, [&](unsigned) {
        return [&](const ai::Input& in) -> Boxes {
            if (in.ticket == 1) {
                started.set_value();
                release.get_future().wait();
                assert(in.nv12->data[0] == 0);
            }
            return {{1, 0.9f, 0, 0, 1, 1}};
        };
    });
    assert(pool.submit(frame, cfg));
    started.get_future().wait();
    frame.data[0] = 42;
    frame.sequence = 0;
    assert(pool.submit(frame, cfg));
    auto deadline = ai::Clock::now() + 3s;
    while (!pool.latest(5s) && ai::Clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    assert(pool.latest(5s));
    release.set_value();
    pool.stop();
    auto result = pool.latest(5s);
    assert(result && result->sequence == 0 && result->boxes.size() == 1);
    assert(!pool.latest(0ms) && !pool.submit(frame, cfg));

    std::promise<void> busy, resume;
    ai::InferencePool slow(1, [&](unsigned) {
        return [&](const ai::Input& in) -> Boxes {
            if (in.ticket == 1) {
                busy.set_value();
                resume.get_future().wait();
                throw std::runtime_error("test");
            }
            return {};
        };
    });
    assert(slow.submit(frame, cfg));
    busy.get_future().wait();
    assert(slow.submit(frame, cfg));
    assert(slow.submit(frame, cfg));
    resume.set_value();
    slow.stop();
    assert(slow.stats().replaced == 1 && slow.stats().failed == 1);
    assert(slow.latest(5s)->ticket == 3);
}
