#pragma once
class PipelineStats;
#include "recording/VideoOutput.hpp"
#include "common/AppConfig.hpp"
#include <memory>
#include <string>

// 输入为 MPP 输出的 Annex B H.264，普通帧每次一个完整访问单元。
class FFmpegStreamOutput final : public VideoOutput
{
public:
    FFmpegStreamOutput(const EncoderConfig& sub, std::string rtsp, std::string rtmp, PipelineStats* stats = nullptr);
    ~FFmpegStreamOutput() override;
    bool open(const std::vector<uint8_t>& header) override;
    bool write(const std::vector<uint8_t>& bytes) override;
    bool close() noexcept override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
