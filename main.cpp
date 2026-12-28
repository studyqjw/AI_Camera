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
    //  1.摄像头参数配置，并注册停止信号
    const auto config = loadConfig(argc, argv);
    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);

    std::unique_ptr<PipelineStats> stats;   //  性能统计变量
    std::optional<StatsReporter> reporter;  //  性能记录
    if (config.statsEnabled) {
        stats = std::make_unique<PipelineStats>();
        reporter.emplace(*stats);
    }
    //  2.注册录像模块、AI推理模块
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

