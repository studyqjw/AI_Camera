#ifndef MPP_ENCODER_HPP
#define MPP_ENCODER_HPP

#include "common/CameraFrame.hpp"
#include "common/AppConfig.hpp"

#include <cstdint>
#include <vector>

#include <rk_mpi.h>
#include <mpp_buffer.h>
#include <mpp_frame.h>
#include <mpp_packet.h>
#include <rk_venc_cfg.h>

class MppEncoder
{
public:
    MppEncoder() = default;
    ~MppEncoder()
    {
        release();
    }

    // 禁止拷贝
    MppEncoder(const MppEncoder&) = delete;
    MppEncoder& operator=(const MppEncoder&) = delete;

    // 初始化编码器
    bool init(const EncoderConfig& config);

    // 获取 SPS、PPS
    bool getHeader(std::vector<uint8_t>& header);

    // H.264 硬件编码
    bool encode( const CameraFrame& frame, std::vector<uint8_t>& output);

    // 取出剩余编码数据
    bool flush(std::vector<uint8_t>& output);

    // 释放资源
    void release();

private:
    // 创建编码器
    bool createEncoder();

    // 配置编码参数
    bool setupConfig();

    // 分配硬件缓冲区
    bool allocateBuffer();

    // 复制 NV12 图像
    bool copyFrame(const CameraFrame& frame);

    // 获取编码数据
    bool getPacket(std::vector<uint8_t>& output);

private:
    // MPP 上下文
    MppCtx ctx = nullptr;
    MppApi* mpi = nullptr;

    // 编码配置
    MppEncCfg encCfg = nullptr;

    // 硬件缓冲区
    MppBufferGroup bufferGroup = nullptr;
    MppBuffer inputBuffer = nullptr;
    MppBuffer packetBuffer = nullptr;

    // 视频配置
    EncoderConfig config{};

    // 图像参数
    int width = 0;
    int height = 0;

    int horStride = 0;
    int verStride = 0;

    size_t frameSize = 0;

    // 编码状态
    bool initialized = false;
    bool finished = false;

    int64_t frameIndex = 0;
};

#endif
