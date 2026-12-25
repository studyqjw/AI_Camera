#ifdef NDEBUG
#undef NDEBUG
#endif
#include "core/FramePool.hpp"
#include <cassert>
#include <future>
#include <vector>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;

int main()
{
    try {
        FramePool invalid(0, 6);
        assert(false);
    } catch (const std::invalid_argument&) {}
    FramePool::SharedFrame survivor;
    {
        FramePool pool(2, 6);
        auto first = pool.acquire();
        auto address = first->data.get();
        first->sequence = 12;
        first->data[0] = 42;
        FramePool::SharedFrame reader = first;
        first.reset();
        auto second = pool.acquire();
        assert(second->data.get() != address);
        second->data[0] = 1;
        assert(reader->data[0] == 42 && !pool.acquire() && !pool.acquire(2ms));
        auto waiting = std::async(std::launch::async, [&] { return pool.acquire(2s); });
        assert(waiting.wait_for(10ms) == std::future_status::timeout);
        reader.reset();
        auto next = waiting.get();
        assert(next && next->data.get() == address && next->sequence == 0);
        *next = {};
        next.reset();
        survivor = pool.acquire();
        assert(survivor->data && survivor->size == 6);
        survivor->data[0] = 9;
    }
    assert(survivor->data[0] == 9);
    survivor.reset();

    FramePool pool(3, 128);
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < 8; ++i)
        workers.emplace_back([&, i] {
            for (int n = 0; n < 1000; ++n) {
                auto frame = pool.acquire(3s);
                assert(frame);
                frame->sequence = i;
                std::this_thread::yield();
                assert(frame->sequence == i);
            }
        });
    for (auto& worker : workers)
        worker.join();
    assert(pool.available() == 3);
}
