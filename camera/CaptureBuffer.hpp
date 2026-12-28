#pragma once

#include "common/CameraFrame.hpp"
#include <mutex>
#include <cstring>
#include <utility>

// The negotiated layout guarantees lines > 0 and stride >= rowBytes.
inline std::size_t captureBytes(std::size_t rowBytes, std::size_t stride, std::size_t lines)
{
    return (lines - 1) * stride + rowBytes;
}

inline void packCaptureRows(uint8_t* dst, const uint8_t* src, std::size_t rowBytes,
                            std::size_t stride, std::size_t lines)
{
    if (stride == rowBytes) {
        std::memcpy(dst, src, rowBytes * lines);
        return;
    }
    for (std::size_t y = 0; y < lines; ++y)
        std::memcpy(dst + y * rowBytes, src + y * stride, rowBytes);
}

// Only one spare is retained. Capture never waits for a consumer to return a frame.
class CaptureBuffer {
public:
    std::unique_ptr<uint8_t[]> take(std::size_t bytes)
    {
        {
            std::lock_guard lock(mutex);
            if (spare.data && spare.size == bytes)
                return std::move(spare.data);
        }
        return std::unique_ptr<uint8_t[]>(new uint8_t[bytes]);
    }

    void recycle(CameraFrame frame)
    {
        std::lock_guard lock(mutex);
        if (!spare.data)
            spare = std::move(frame);
    }

private:
    std::mutex mutex;
    CameraFrame spare{};
};
