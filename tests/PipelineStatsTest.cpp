#ifdef NDEBUG
#undef NDEBUG
#endif
#include "core/PipelineStats.hpp"
#include "core/FramePool.hpp"
#include "core/BoundedQueue.hpp"
#include <cassert>
#include <iostream>
#include <vector>

int main()
{
    PipelineStats stats;
    FramePool pool(2, 6, &stats);
    auto a = pool.acquire();
    auto b = pool.acquire();
    assert(!pool.acquire());
    a->data.reset();
    a.reset();
    a = pool.acquire();
    assert(stats.pool.capacity.get() == 2 && stats.pool.bytes.get() == 12);
    assert(stats.pool.acquired.get() == 3 && stats.pool.misses.get() == 1);
    assert(stats.pool.peak.get() == 2 && stats.pool.reallocations.get() == 1);

    BoundedQueue<int, 1> queue;
    bool replaced = true;
    assert(queue.push(1, decltype(queue)::Full::ReplaceOldest, &replaced) && !replaced);
    assert(queue.push(2, decltype(queue)::Full::ReplaceOldest, &replaced) && replaced);
    assert(!queue.push(3, decltype(queue)::Full::Reject, &replaced) && !replaced);
    assert(queue.pop() == 2);

    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i)
        threads.emplace_back([&] {
            for (int j = 1; j <= 100; ++j) {
                stats.ai.completed.add();
                stats.ai.inference.observe(std::chrono::microseconds(j));
            }
        });
    for (auto& t : threads) t.join();
    assert(stats.ai.completed.get() == 400);
    const auto result = stats.json(true);
    assert(result.find(R"("n":400,"mean_us":50.500,"p95_us":96,"p99_us":104)") != std::string::npos);
    assert(result.find(R"("final":true)") != std::string::npos);
    assert(stats.json(false).find(R"("final":false)") != std::string::npos);
    std::cout << result << '\n';
    StatsReporter report(stats);
}
