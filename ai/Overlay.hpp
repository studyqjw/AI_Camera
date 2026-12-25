#pragma once
#include "core/FramePool.hpp"
#include "ai/InferencePool.hpp"

namespace ai {
// The AI input remains immutable. Both encoders share the returned NV12 copy.
SharedFrame overlay(FramePool& pool, SharedFrame source,
                              const CameraConfig& cfg, const std::vector<Detection>& boxes);
}
