#pragma once
#include "recording/VideoOutput.hpp"
#include <fstream>
#include <string>

class VideoWriter final : public VideoOutput
{
public:
    explicit VideoWriter(const std::string& path);
    bool open(const std::vector<uint8_t>& header) override;
    bool write(const std::vector<uint8_t>& bytes) override;
    bool close() noexcept override;

private:
    std::string path;
    std::ofstream file;
};
