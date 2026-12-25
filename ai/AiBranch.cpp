#include "ai/AiBranch.hpp"
#include "core/VideoPipeline.hpp"
#ifdef V1_RKNN
#include "ai/Overlay.hpp"
#include "ai/RknnModel.hpp"
#endif
#include <iostream>
#include "core/PipelineStats.hpp"
#include <stdexcept>
#include <utility>

namespace ai {
AiBranch::AiBranch(const AIConfig& config, PipelineStats* stats) : config(config), stats(stats)
{
    if (!config.model.empty()) {
#ifdef V1_RKNN
        pool = std::make_unique<InferencePool>(config.workers, [model = config.model](unsigned worker) {
            return makeRknnDetector(model, worker);
        }, stats);
        std::cerr << "AI YOLOv8 ready: " << config.model << '\n';
#else
        throw std::runtime_error("V1_AI_MODEL requires a build with -DV1_RKNN=ON");
#endif
    } else if (config.probe) {
        std::cerr << "AI pipeline probe only (no model loaded)\n";
        pool = std::make_unique<InferencePool>(config.workers, [](unsigned) {
            return [](const Input&) { return std::vector<Detection>{}; };
        }, stats);
    }
}

void AiBranch::attach(VideoPipeline& pipeline)
{
    if (!pool) return;
#ifdef V1_RKNN
    if (!config.model.empty() && config.overlay) {
        pipeline.setOverlay([this](FramePool& frames, FramePool::SharedFrame src,
                                   const CameraConfig& camera) {
            auto result = pool->latest(config.overlayMaxAge);
            if (!result || result->boxes.empty()) return src;
            auto dst = timed(stats ? &stats->ai.overlay : nullptr,
                             [&] { return ai::overlay(frames, src, camera, result->boxes); });
            if (stats) (dst == src ? stats->ai.fallback : stats->ai.overlays).add();
            return dst;
        });
    }
#endif
    pipeline.setFrameHandler([this](FramePool::SharedFrame frame, const CameraConfig& camera) {
        submit(std::move(frame), camera);
    });
}

void AiBranch::submit(FramePool::SharedFrame frame, const CameraConfig& camera)
{
    report();
    if (!pool->submit(frame, camera)) {
        if (stats) stats->ai.rejected.add();
        std::cerr << "AI rejected frame " << frame->sequence << '\n';
    }
}

void AiBranch::report()
{
    if (config.model.empty()) return;
    auto result = pool->latest(config.reportMaxAge);
    if (!result || result->ticket <= printed) return;
    printed = result->ticket;
    std::cout << "AI frame=" << result->sequence << " count=" << result->boxes.size();
    for (const auto& b : result->boxes)
        std::cout << " class=" << b.classId << " score=" << b.confidence
                  << " xyxy=" << b.left << ',' << b.top << ',' << b.right << ',' << b.bottom;
    std::cout << '\n';
}

bool AiBranch::finish()
{
    if (!pool) return true;
    pool->stop();
    report();
    const auto s = pool->stats();
    const bool detect = !config.model.empty();
    std::cerr << (detect ? "AI accepted=" : "AI probe accepted=") << s.accepted
              << " replaced=" << s.replaced << " completed=" << s.completed
              << " failed=" << s.failed << '\n';
    return !detect || s.completed != 0;
}
}
