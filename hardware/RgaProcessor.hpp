#ifndef RGA_PROCESSOR_HPP
#define RGA_PROCESSOR_HPP

#include "common/CameraFrame.hpp"
#include "common/AppConfig.hpp"

class RgaProcessor
{
public:
    RgaProcessor() = default;
    ~RgaProcessor() = default;

    RgaProcessor(const RgaProcessor&) = delete;
    RgaProcessor& operator=(const RgaProcessor&) = delete;

    // 紧密排列的 YUYV 422 转 NV12，保持 width × height。禁止原地转换。
    bool yuyvToNV12(const CameraFrame& src, CameraFrame& dst,
                    const CameraConfig& config) const;

    // 同步缩放整帧紧密排列的 NV12，输入和输出必须为不同对象。
    // 输入尺寸为 width × height，输出尺寸由 output 指定。
    // 失败时清空 dst，原地调用则直接返回 false 并保留输入。
    bool resizeNV12(const CameraFrame& src, CameraFrame& dst,
                    const CameraConfig& config, const EncoderConfig& output) const;
};

#endif
