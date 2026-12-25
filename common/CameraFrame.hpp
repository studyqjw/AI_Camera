#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

struct CameraFrame {
    std::unique_ptr<uint8_t[]> data;
    std::size_t size;
    uint32_t sequence;
};

using WritableFrame = std::shared_ptr<CameraFrame>;
using SharedFrame = std::shared_ptr<const CameraFrame>;
