#include "pipeline/VideoPipeline.hpp"
#include "recording/VideoWriter.hpp"
#include "ai/AiBranch.hpp"
#include <exception>
#include "core/PipelineStats.hpp"
#include <optional>
#include <memory>
#include "common/AppConfig.hpp"
#include <csignal>
#include <iostream>

namespace {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> stopRequested{false};
void requestStop(int) 
{ 
    stopRequested.store(true, std::memory_order_relaxed); 
}
}

int main(int argc, char** argv)
try
{
    const auto config = loadConfig(argc, argv);
    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);

    std::unique_ptr<PipelineStats> stats;
    std::optional<StatsReporter> reporter;
    if (config.statsEnabled) {
        stats = std::make_unique<PipelineStats>();
        reporter.emplace(*stats);
    }

    VideoWriter writer(config.recording.path);

    ai::AiBranch inference(config.ai, stats.get());
    VideoPipeline pipeline(config, stats.get());
    if (config.recording.enabled)
        pipeline.addOutput(writer);
    inference.attach(pipeline);

    const bool ok = pipeline.run(config.camera.device.c_str(), config.frameLimit, stopRequested);
    const bool aiOk = inference.finish();
    return ok && aiOk ? 0 : 1;
}
catch (const std::exception& error)
{
    std::cerr << error.what() << '\n';
    return 1;
}

