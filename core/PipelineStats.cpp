#include "core/PipelineStats.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>
#ifdef __linux__
#include <sys/resource.h>
#endif

// Eight buckets per power of two, starting at 1 us. Saturate the last bucket.
void PipelineStats::Latency::observe(Clock::duration duration)
{
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
    uint64_t us = (ns + 999) / 1000;
    size_t offset = 0;
    while (us > 16 && offset + 16 < bins.size()) {
        us = (us + 1) / 2;
        offset += 8;
    }
    bins[std::min<uint64_t>(offset + std::max<uint64_t>(1, us) - 1, bins.size()-1)].add();
    totalNs.add(ns);
}

namespace {
std::ostream& operator<<(std::ostream& out, const PipelineStats::Counter& c)
{
    return out << c.get();
}

std::ostream& operator<<(std::ostream& out, const PipelineStats::Latency& latency)
{
    std::array<uint64_t, 192> cumulative{};
    uint64_t count = 0;
    for (size_t i = 0; i < cumulative.size(); ++i)
        cumulative[i] = count += latency.bins[i].get();
    auto percentile = [&](unsigned percent) -> uint64_t {
        if (!count) return 0;
        size_t i = std::lower_bound(cumulative.begin(), cumulative.end(),
                                    (count * percent + 99) / 100) - cumulative.begin();
        if (i < 16) return i + 1;
        return (9 + i % 8) << (i / 8 - 1);
    };
    return out << "{\"n\":" << count << ",\"mean_us\":"
               << (count ? latency.totalNs.get() / 1000.0 / count : 0)
               << ",\"p95_us\":" << percentile(95) << ",\"p99_us\":" << percentile(99) << '}';
}
}

double PipelineStats::cpuSeconds()
{
#ifdef __linux__
    timespec t{};
    if (!clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t))
        return t.tv_sec + t.tv_nsec / 1e9;
#endif
    return double(std::clock()) / CLOCKS_PER_SEC;
}

std::string PipelineStats::json(bool final) const
{
    const double seconds = std::max(1e-9, std::chrono::duration<double>(Clock::now()-started).count());
    auto fps = [seconds](const Counter& c) { return c.get() / seconds; };
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3)
        << "{\"final\":" << (final ? "true" : "false") << ",\"elapsed_s\":" << seconds
        << ",\"cpu_pct\":" << (cpuSeconds()-cpuStart)*100/seconds;
#ifdef __linux__
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) out << ",\"peak_rss_kib\":" << usage.ru_maxrss;
#endif
    out << ",\"capture\":{\"frames\":" << capture.frames << ",\"fps\":" << fps(capture.frames)
        << ",\"replaced\":" << capture.replaced << ",\"empty_reads\":" << capture.emptyReads
        << ",\"read\":" << capture.read << "},\"pool\":{\"capacity\":" << pool.capacity
        << ",\"bytes\":" << pool.bytes << ",\"peak_used\":" << pool.peak
        << ",\"acquired\":" << pool.acquired << ",\"misses\":" << pool.misses
        << ",\"reallocations\":" << pool.reallocations
        << "},\"rga\":{\"frames\":" << rga.frames << ",\"fps\":" << fps(rga.frames)
        << ",\"failures\":" << rga.failures << ",\"convert\":" << rga.convert
        << ",\"resize\":" << rga.resize
        << "},\"recording\":{\"accepted\":" << recording.accepted << ",\"rejected\":" << recording.rejected
        << ",\"encoded\":" << recording.encoded << ",\"fps\":" << fps(recording.encoded)
        << ",\"packets\":" << recording.packets << ",\"bytes\":" << recording.bytes
        << ",\"failures\":" << recording.failures << ",\"encode\":" << recording.encode
        << ",\"write\":" << recording.write << "},\"network\":{\"accepted\":" << network.accepted
        << ",\"replaced\":" << network.replaced << ",\"encoded\":" << network.encoded
        << ",\"fps\":" << fps(network.encoded) << ",\"failures\":" << network.failures
        << ",\"encode\":" << network.encode;
    auto publisher = [&](const char* key, const Publisher& p) {
        out << ",\"" << key << "\":{\"sent\":" << p.sent << ",\"fps\":" << fps(p.sent)
            << ",\"discarded\":" << p.discarded << ",\"errors\":" << p.errors
            << ",\"connections\":" << p.connections << '}';
    };
    publisher("rtsp", network.rtsp);
    publisher("rtmp", network.rtmp);
    out << "},\"ai\":{\"accepted\":" << ai.accepted << ",\"replaced\":" << ai.replaced
        << ",\"completed\":" << ai.completed << ",\"fps\":" << fps(ai.completed)
        << ",\"failed\":" << ai.failed << ",\"rejected\":" << ai.rejected
        << ",\"overlays\":" << ai.overlays << ",\"fallback\":" << ai.fallback
        << ",\"inference\":" << ai.inference << ",\"overlay\":" << ai.overlay << "}}";
    return out.str();
}

StatsReporter::StatsReporter(PipelineStats& stats) : stats(stats), worker([this] {
    std::unique_lock lock(mutex);
    while (!ready.wait_for(lock, std::chrono::seconds(5), [this] { return stopping; })) {
        lock.unlock();
        print(false);
        lock.lock();
    }
}) {}

StatsReporter::~StatsReporter()
{
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    ready.notify_one();
    worker.join();
    print(true);
}

void StatsReporter::print(bool final) noexcept
{
    try {
        const auto line = stats.json(final);
        std::fprintf(stderr, "PipelineStats %s\n", line.c_str());
    } catch (...) {
        std::fputs("PipelineStats unavailable\n", stderr);
    }
}
