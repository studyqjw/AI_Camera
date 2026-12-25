#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ai/AiBranch.hpp"
#include "ai/RknnModel.hpp"
#include "pipeline/VideoPipeline.hpp"
#include <cassert>
#include <iostream>
#include <sstream>
#include <stdexcept>

#ifdef V1_RKNN
ai::InferencePool::Detector ai::makeRknnDetector(std::string path, unsigned)
{
    return [path](const Input& input) {
        if (path == "fail") throw std::runtime_error("mock inference error");
        assert(input.nv12->sequence == 42);
        return std::vector<Detection>{{0, .9f, 0, 0, 2, 2}};
    };
}
#endif

// Exercise the registered callbacks without camera or encoder hardware.
void VideoPipeline::setFrameHandler(FrameHandler handler)
{
    Framefeedback = std::move(handler);
}

bool VideoPipeline::run(const char*, uint64_t, const std::atomic<bool>&)
{
    assert(bool(Framefeedback) == (config.ai.probe || !config.ai.model.empty()));
    assert(bool(overlay) == (!config.ai.model.empty() && config.ai.overlay));
    FramePool frames(2, 6);
    auto frame = frames.acquire();
    frame->sequence = 42;
    if (overlay) assert(overlay(frames, frame, config.camera) == frame);
    if (Framefeedback) Framefeedback(frame, config.camera);
    return true;
}

static bool run(const AppConfig& cfg)
{
    ai::AiBranch branch(cfg.ai);
    VideoPipeline pipeline(cfg);
    branch.attach(pipeline);
    std::atomic<bool> stop{false};
    assert(pipeline.run("mock", 1, stop));
    return branch.finish();
}

int main()
{
    AppConfig cfg;
    cfg.camera.width = cfg.camera.height = 2;
    std::ostringstream output, logs;
    auto* out = std::cout.rdbuf(output.rdbuf());
    auto* err = std::cerr.rdbuf(logs.rdbuf());
    assert(run(cfg));
    assert(logs.str().empty());
    cfg.ai.probe = true;
    assert(run(cfg));
    assert(logs.str().find("AI probe accepted=1 replaced=0 completed=1 failed=0") != std::string::npos);
    assert(output.str().empty());
    cfg.ai.model = "mock";
#ifdef V1_RKNN
    assert(run(cfg));
    assert(output.str().find("AI frame=42 count=1") != std::string::npos);
    cfg.ai.overlay = false;
    assert(run(cfg));
    cfg.ai.model = "fail";
    assert(!run(cfg));
#else
    try {
        run(cfg);
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(std::string(e.what()).find("V1_RKNN=ON") != std::string::npos);
    }
#endif
    std::cout.rdbuf(out);
    std::cerr.rdbuf(err);
}
