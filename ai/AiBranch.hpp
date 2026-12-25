#pragma once

#include "ai/InferencePool.hpp"
#include <memory>

class VideoPipeline;

namespace ai {
class AiBranch {
public:
    explicit AiBranch(const AIConfig& config, PipelineStats* stats = nullptr);
    AiBranch(const AiBranch&) = delete;
    AiBranch& operator=(const AiBranch&) = delete;

    // Call before run(). The branch must outlive the pipeline callbacks.
    void attach(VideoPipeline& pipeline);
    bool finish();

private:
    void submit(FramePool::SharedFrame frame, const CameraConfig& camera);
    void report();

    AIConfig config;
    PipelineStats* stats;
    std::unique_ptr<InferencePool> pool;
    uint64_t printed = 0;
};
}
