#include "core/FramePool.hpp"
#include "common/AppConfig.hpp"
#include "core/FrameQueues.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>
#include <vector>

// Only this single-threaded executable intercepts array allocations.
// Scalar allocations (including shared_ptr control blocks) are not counted.
static std::size_t pixelBytes, allocations;
void* operator new[](std::size_t bytes)
{
    void* p = ::operator new(bytes);
    if (bytes == pixelBytes) ++allocations;
    return p;
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

using Clock = std::chrono::steady_clock;
constexpr int warmup = 128;
constexpr int rounds = 8;
constexpr auto depth = SharedFrameQueue::capacity;
static volatile unsigned checksum;

static void run(int width, int height, int round, int count, bool fill, bool pooled)
{
    pixelBytes = std::size_t(width) * height * 3 / 2;
    const auto slots = 2 * (depth + 1) + AIConfig{}.workers + 2;
    std::array<SharedFrame, depth> held{};
    std::vector<long long> samples(count);
    allocations = 0;
    std::unique_ptr<FramePool> pool;
    if (pooled) pool = std::make_unique<FramePool>(slots, pixelBytes);
    const auto initial = allocations;
    if (initial != (pooled ? slots : 0)) throw std::runtime_error("unexpected setup count");

    long long sum = 0;
    for (int i = 0; i < warmup + count; ++i) {
        if (i == warmup) allocations = 0;
        const auto start = Clock::now();
        WritableFrame frame;
        if (pooled) {
            frame = pool->acquire();
        } else {
            frame = std::make_shared<CameraFrame>();
            frame->data.reset(new uint8_t[pixelBytes]);
            frame->size = pixelBytes;
        }
        if (!frame || frame->size != pixelBytes) throw std::runtime_error("invalid buffer");
        frame->sequence = i;
        if (fill) std::memset(frame->data.get(), i, pixelBytes);
        // Publish the buffer and retire the oldest reference inside the timed region.
        auto& slot = held[i % depth];
        slot = std::move(frame);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now() - start).count();
        if (fill) {
            const auto byte = slot->data[(std::size_t(i) * 7919) % pixelBytes];
            if (byte != static_cast<uint8_t>(i)) throw std::runtime_error("pixel mismatch");
            checksum += byte;
        }
        if (i >= warmup) {
            samples[i - warmup] = elapsed;
            sum += elapsed;
        }
    }
    const auto measured = allocations;
    if (measured != (pooled ? 0u : std::size_t(count))) throw std::runtime_error("unexpected allocation count");
    held.fill(nullptr);
    if (pool && pool->available() != slots) throw std::runtime_error("unreturned frame");
    std::sort(samples.begin(), samples.end());
    std::cout << width << 'x' << height << ',' << (fill ? "fill" : "manage") << ','
              << round << ',' << (pooled ? "pool" : "heap") << ',' << count << ','
              << initial << ',' << measured << ',' << sum / double(count) << ','
              << samples[(count * 95 - 1) / 100] << ',' << samples[(count * 99 - 1) / 100] << '\n';
}

int main()
{
    std::cout << "resolution,workload,round,mode,frames,setup_arrays,timed_arrays,mean_ns,p95_ns,p99_ns\n";
    for (auto [w,h] : {std::pair{640,480}, {1280,720}, {1920,1080}}) {
        for (bool fill : {false, true}) {
            for (int r = 0; r < rounds; ++r) {
                for (int k = 0; k < 2; ++k)
                    run(w, h, r + 1, fill ? 2000 : 50000, fill, (r + k) % 2 != 0);
            }
        }
    }
}
