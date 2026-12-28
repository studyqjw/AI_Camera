#pragma once
#include <cstdint>
#include <vector>

// 同步消费 H.264 裸码流。异步发送时须自行保存数据，调用返回后缓冲区会复用。
class VideoOutput
{
public:
    virtual ~VideoOutput() = default;
    virtual bool open(const std::vector<uint8_t>& header) = 0;
    virtual bool write(const std::vector<uint8_t>& bytes) = 0;
    virtual bool writeAt(const std::vector<uint8_t>& bytes, int64_t) { return write(bytes); }
    virtual bool close() noexcept = 0;
};
