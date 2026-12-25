#include "hardware/RgaProcessor.hpp"

#include <cstring>
#include <rga/im2d.h>
#include <iostream>
#include <limits>
#include <new>

namespace
{
bool nv12Size(int width, int height, size_t& bytes)
{
    if (width <= 0 || height <= 0 || (width & 1) || (height & 1))
        return false;

    // Y 平面占 height 行，交错 UV 平面占 height / 2 行。
    const size_t rows = static_cast<size_t>(height) + height / 2;
    if (static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / rows)
        return false;

    bytes = rows * width;
    return true;
}

bool processToNV12(const CameraFrame& src, CameraFrame& dst,
                   const CameraConfig& config, int srcFormat, int width, int height)
{
    if (&src == &dst)
        return false;

    const bool convert = srcFormat == RK_FORMAT_YUYV_422;
    size_t srcSize, dstSize;
    if (!src.data || !nv12Size(config.width, config.height, srcSize) ||
        !nv12Size(width, height, dstSize))
    {
        std::cerr << "Invalid frame or dimensions\n";
        dst = {};
        return false;
    }

    if (convert)
    {
        // Camera::readFrame 已去掉行尾填充，每两个像素占四字节。
        const size_t pixels = static_cast<size_t>(config.width) * config.height;
        if (pixels > std::numeric_limits<size_t>::max() / 2)
        {
            dst = {};
            return false;
        }
        srcSize = pixels * 2;
    }
    if (src.size != srcSize)
    {
        std::cerr << "Unexpected input size: " << src.size << ", expected " << srcSize << '\n';
        dst = {};
        return false;
    }

    // 保留可复用的缓冲区，仅在缩放成功后交付有效帧。
    std::unique_ptr<uint8_t[]> output;
    if (dst.data && dst.size == dstSize)
        output.swap(dst.data);
    dst = {};

    if (!output)
    {
        output.reset(new (std::nothrow) uint8_t[dstSize]);
        if (!output)
        {
            std::cerr << "Failed to allocate NV12 output buffer\n";
            return false;
        }
    }

    rga_buffer_t srcBuffer = wrapbuffer_virtualaddr(
        src.data.get(), config.width, config.height, srcFormat);
    rga_buffer_t dstBuffer = wrapbuffer_virtualaddr(
        output.get(), width, height, RK_FORMAT_YCbCr_420_SP);

    im_rect rect{};
    IM_STATUS status = imcheck(srcBuffer, dstBuffer, rect, rect);
    if (status != IM_STATUS_NOERROR)
    {
        std::cerr << "RGA parameter check failed: " << imStrError(status) << '\n';
        return false;
    }

    status = convert
        ? imcvtcolor(srcBuffer, dstBuffer, srcFormat, RK_FORMAT_YCbCr_420_SP,
                     IM_COLOR_SPACE_DEFAULT, 1)
        : imresize(srcBuffer, dstBuffer, 0, 0, INTER_LINEAR, 1);
    if (status != IM_STATUS_SUCCESS)
    {
        std::cerr << (convert ? "RGA YUYV conversion failed: " : "RGA resize failed: ")
                  << imStrError(status) << '\n';
        return false;
    }

    dst.data.swap(output);
    dst.size = dstSize;
    dst.sequence = src.sequence;
    return true;
}
}

bool RgaProcessor::yuyvToNV12(const CameraFrame& src, CameraFrame& dst,
                              const CameraConfig& config) const
{
    return processToNV12(src, dst, config, RK_FORMAT_YUYV_422, config.width, config.height);
}

bool RgaProcessor::resizeNV12(const CameraFrame& src, CameraFrame& dst,
                              const CameraConfig& config, const EncoderConfig& output) const
{
    return processToNV12(src, dst, config, RK_FORMAT_YCbCr_420_SP, output.width, output.height);
}

