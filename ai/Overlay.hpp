#pragma once
#include "ai/InferencePool.hpp"

namespace ai {
// The AI input remains immutable. Both encoders share the returned NV12 copy.
FramePool::SharedFrame overlay(FramePool& pool, FramePool::SharedFrame source,
                              const CameraConfig& cfg, const std::vector<Detection>& boxes);
}
