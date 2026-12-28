#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

struct CameraFrame {
    std::unique_ptr<uint8_t[]> data;
    std::size_t size;
    uint32_t sequence;
    int64_t capturedUs = 0; // steady_clock, shared with audio
    int64_t wallSeconds = 0;
};

using WritableFrame = std::shared_ptr<CameraFrame>;
using SharedFrame = std::shared_ptr<const CameraFrame>;
