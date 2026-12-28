#include "pipeline/VideoPipeline.hpp"
#include "recording/VideoWriter.hpp"
#ifdef V1_FFMPEG
#include "recording/Mp4Writer.hpp"
#endif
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
std::atomic<bool> eventActive{false};
void changeEvent(int signal)
{
    eventActive.store(signal == SIGUSR1, std::memory_order_relaxed);
}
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
    std::unique_ptr<VideoOutput> writer;
    if (config.recording.enabled) {
        if (config.recording.mp4()) {
#ifdef V1_FFMPEG
            if (config.recording.eventMode) {
                std::signal(SIGUSR1, changeEvent);
                std::signal(SIGUSR2, changeEvent);
                std::cerr << "Event recording: SIGUSR1 start, SIGUSR2 end\n";
            }
            writer = std::make_unique<Mp4Writer>(config.recording, config.camera, &eventActive);
#else
            throw std::runtime_error("MP4 recording requires V1_FFMPEG=ON");
#endif
        } else {
            writer = std::make_unique<VideoWriter>(config.recording.path);
        }
    }
    ai::AiBranch inference(config.ai, stats.get());
    VideoPipeline pipeline(config, stats.get());
    if (writer)
        pipeline.addOutput(*writer);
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

