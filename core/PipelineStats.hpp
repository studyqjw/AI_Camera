#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

// One instance per run. All producers must stop before its final snapshot.
class PipelineStats {
public:
    using Clock = std::chrono::steady_clock;
    struct Counter {
        std::atomic<uint64_t> value{0};
        void add(uint64_t n = 1) { value.fetch_add(n, std::memory_order_relaxed); }
        uint64_t get() const { return value.load(std::memory_order_relaxed); }
        void set(uint64_t n) { value.store(n, std::memory_order_relaxed); }
    };
    struct Latency {
        std::array<Counter, 192> bins{};
        Counter totalNs;
        void observe(Clock::duration duration);
    };
    struct Publisher {
        Counter sent, discarded, errors, connections;
    };
    struct Capture { Counter frames, replaced, emptyReads; Latency read; } capture;
    struct Pool { Counter capacity, bytes, peak, acquired, misses, reallocations; } pool;
    struct Processing { Counter frames, failures; Latency convert, resize; } rga;
    struct Recording {
        Counter accepted, rejected, encoded, packets, bytes, failures;
        Latency encode, write;
    } recording;
    struct Network {
        Counter accepted, replaced, encoded, failures;
        Latency encode;
        Publisher rtsp, rtmp;
    } network;
    struct Inference {
        Counter accepted, replaced, completed, failed, rejected, overlays, fallback;
        Latency inference, overlay;
    } ai;

    std::string json(bool final) const;
private:
    Clock::time_point started = Clock::now();
    double cpuStart = cpuSeconds();
    static double cpuSeconds();
};

// A null latency bypasses both clock reads.
template<class F>
auto timed(PipelineStats::Latency* latency, F&& work)
{
    if (!latency) return work();
    const auto start = PipelineStats::Clock::now();
    auto result = work();
    latency->observe(PipelineStats::Clock::now() - start);
    return result;
}

class StatsReporter {
public:
    explicit StatsReporter(PipelineStats& stats);
    ~StatsReporter();
private:
    void print(bool final) noexcept;
    PipelineStats& stats;
    std::mutex mutex;
    std::condition_variable ready;
    bool stopping = false;
    std::thread worker;
};
