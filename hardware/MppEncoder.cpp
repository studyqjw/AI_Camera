#include "hardware/MppEncoder.hpp"

#include <iostream>
#include <limits>
#include <vector>
#include <cstdint>
#include <cstring>

using namespace std;

// 初始化编码器
bool MppEncoder::init(const EncoderConfig& config)
{
    // 1. 防止重复初始化
    if (initialized)
    {
        cerr << "MPP already initialized" << endl;
        return false;
    }
    // 2. 检查输入参数
    if (config.width <= 0 ||
        config.height <= 0 ||
        (config.width & 1) ||
        (config.height & 1) ||
        config.fps <= 0 ||
        config.bitrate <= 0 ||
        config.gop <= 0)
    {
        cerr << "Invalid encoder config" << endl;
        return false;
    }

    this->config = config;
    width = config.width;
    height = config.height;

     // 4. 检查对齐计算是否会溢出
    const int maxInt = numeric_limits<int>::max();

    if (width > maxInt - 63 || height > maxInt - 63)
    {
        return false;
    }

    // 5. 设置图像 stride
    horStride = (width + 15) & ~15;
    verStride = (height + 15) & ~15;

    // 6. 计算缓冲区容量
    const size_t alignedWidth = (horStride + 63) & ~63;
    const size_t alignedHeight = (verStride + 63) & ~63;

    const size_t rows = alignedHeight + alignedHeight / 2;

    if (alignedWidth > numeric_limits<size_t>::max() / rows)
    {
        return false;
    }

    frameSize = alignedWidth * rows;

    // 7. 创建编码器
    if (!createEncoder())
    {
        release();
        return false;
    }

    // 8. 设置编码参数
    if (!setupConfig())
    {
        release();
        return false;
    }

    // 9. 分配缓冲区
    if (!allocateBuffer())
    {
        release();
        return false;
    }

    initialized = true;

    return true;
}

bool MppEncoder::createEncoder()
{
    MPP_RET ret;

    // 1. 创建 MPP 上下文
    ret = mpp_create(&ctx, &mpi);

    if (ret != MPP_OK)
    {
        std::cerr << "mpp_create failed: "
                  << ret << '\n';
        return false;
    }

    // 2. 设置输出阻塞模式
    MppPollType timeout = MPP_POLL_BLOCK;

    ret = mpi->control(
        ctx,
        MPP_SET_OUTPUT_TIMEOUT,
        &timeout
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Set output timeout failed: "
                  << ret << '\n';
        return false;
    }

    // 3. 初始化 H.264 编码器
    ret = mpp_init(
        ctx,
        MPP_CTX_ENC,
        MPP_VIDEO_CodingAVC
    );

    if (ret != MPP_OK)
    {
        std::cerr << "mpp_init failed: "
                  << ret << '\n';
        return false;
    }

    // 4. 创建编码配置对象
    ret = mpp_enc_cfg_create(&encCfg, 0);

    if (ret != MPP_OK)
    {
        std::cerr << "Create encoder config failed: "
                  << ret << '\n';
        return false;
    }

    // 5. 获取默认编码配置
    ret = mpi->control(
        ctx,
        MPP_ENC_GET_CFG,
        encCfg
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Get encoder config failed: "
                  << ret << '\n';
        return false;
    }

    return true;
}

bool MppEncoder::setupConfig()
{
    // 统一检查每一项配置的返回值
    auto setConfig = [this](const char* key, RK_S32 value)
    {
        MPP_RET ret = mpp_enc_cfg_set_s32(
            encCfg,
            key,
            value
        );

        if (ret != MPP_OK)
        {
            std::cerr << "Set " << key
                      << " failed: " << ret << '\n';
            return false;
        }

        return true;
    };

    // 1. 输入图像参数
    if (!setConfig("prep:width", width) ||
        !setConfig("prep:height", height) ||
        !setConfig("prep:hor_stride", horStride) ||
        !setConfig("prep:ver_stride", verStride) ||
        !setConfig("prep:format", MPP_FMT_YUV420SP))
    {
        return false;
    }

    // 2. 码率控制
    const int64_t bitrate = config.bitrate;

    const int64_t bpsMax = bitrate * 17 / 16;
    const int64_t bpsMin = bitrate * 15 / 16;

    if (bpsMax > std::numeric_limits<RK_S32>::max())
    {
        return false;
    }

    if (!setConfig("rc:mode", MPP_ENC_RC_MODE_CBR) ||
        !setConfig("rc:bps_target", config.bitrate) ||
        !setConfig("rc:bps_max", static_cast<RK_S32>(bpsMax)) ||
        !setConfig("rc:bps_min", static_cast<RK_S32>(bpsMin)))
    {
        return false;
    }

    // 3. 输入帧率
    if (!setConfig("rc:fps_in_flex", 0) ||
        !setConfig("rc:fps_in_num", config.fps) ||
        !setConfig("rc:fps_in_denom", 1))
    {
        return false;
    }

    // 4. 输出帧率
    if (!setConfig("rc:fps_out_flex", 0) ||
        !setConfig("rc:fps_out_num", config.fps) ||
        !setConfig("rc:fps_out_denom", 1))
    {
        return false;
    }

    // 5. GOP
    if (!setConfig("rc:gop", config.gop))
    {
        return false;
    }

    // 6. 提交配置
    MPP_RET ret = mpi->control(
        ctx,
        MPP_ENC_SET_CFG,
        encCfg
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Set encoder config failed: "
                  << ret << '\n';
        return false;
    }

    return true;
}

bool MppEncoder::allocateBuffer()
{
    MPP_RET ret;

    // 1. 创建内部缓冲区组
    ret = mpp_buffer_group_get_internal(
        &bufferGroup,
        static_cast<MppBufferType>(
            MPP_BUFFER_TYPE_DRM |
            MPP_BUFFER_FLAGS_CACHABLE
        )
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Create buffer group failed: "
                  << ret << '\n';
        return false;
    }

    // 2. 申请输入图像缓冲区
    ret = mpp_buffer_get(
        bufferGroup,
        &inputBuffer,
        frameSize
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Allocate input buffer failed: "
                  << ret << '\n';
        return false;
    }

    // 3. 申请输出码流缓冲区
    ret = mpp_buffer_get(
        bufferGroup,
        &packetBuffer,
        frameSize
    );

    if (ret != MPP_OK)
    {
        std::cerr << "Allocate packet buffer failed: "
                  << ret << '\n';
        return false;
    }

    return true;
}


void MppEncoder::release()
{
    // 1. 销毁编码器上下文
    if (ctx)
    {
        mpp_destroy(ctx);
        ctx = nullptr;
    }

    mpi = nullptr;

    // 2. 释放编码配置
    if (encCfg)
    {
        mpp_enc_cfg_deinit(encCfg);
        encCfg = nullptr;
    }

    // 3. 释放输入缓冲区
    if (inputBuffer)
    {
        mpp_buffer_put(inputBuffer);
        inputBuffer = nullptr;
    }

    // 4. 释放输出缓冲区
    if (packetBuffer)
    {
        mpp_buffer_put(packetBuffer);
        packetBuffer = nullptr;
    }

    // 5. 释放缓冲区组
    if (bufferGroup)
    {
        mpp_buffer_group_put(bufferGroup);
        bufferGroup = nullptr;
    }

    // 6. 重置状态
    initialized = false;
    finished = false;
    frameIndex = 0;
    
    width = 0;
    height = 0;

    horStride = 0;
    verStride = 0;

    frameSize = 0;
}


bool MppEncoder::getHeader(std::vector<uint8_t>& header)
{
    // 1. 清空上一次的数据
    header.clear();

    // 2. 检查编码器状态
    if (!initialized || !ctx || !mpi || !packetBuffer)
    {
        std::cerr << "MPP encoder not initialized\n";
        return false;
    }

    // 3. 创建 MppPacket
    MppPacket packet = nullptr;

    MPP_RET ret = mpp_packet_init_with_buffer(
        &packet,
        packetBuffer
    );

    if (ret != MPP_OK)
    {
        std::cerr << "mpp_packet_init_with_buffer failed: "
                  << ret << '\n';
        return false;
    }

    // 自动释放临时 packet
    struct PacketGuard
    {
        MppPacket& packet;

        ~PacketGuard()
        {
            mpp_packet_deinit(&packet);
        }
    } guard{packet};

    // 4. 清空有效数据长度
    mpp_packet_set_length(packet, 0);

    // 5. 获取 SPS、PPS
    ret = mpi->control(
        ctx,
        MPP_ENC_GET_HDR_SYNC,
        packet
    );

    if (ret != MPP_OK)
    {
        std::cerr << "MPP_ENC_GET_HDR_SYNC failed: "
                  << ret << '\n';
        return false;
    }

    // 6. 获取编码头数据地址和长度
    const uint8_t* data = static_cast<const uint8_t*>(
        mpp_packet_get_pos(packet)
    );

    size_t length = mpp_packet_get_length(packet);

    // 7. 检查数据
    if (!data || length == 0)
    {
        std::cerr << "Invalid MPP header\n";
        return false;
    }

    // 8. 复制到输出容器
    header.assign(data, data + length);

    return true;
}


bool MppEncoder::copyFrame(const CameraFrame& frame)
{
    // 1. 检查编码器状态
    if (!initialized || !inputBuffer)
    {
        std::cerr << "MPP encoder not initialized\n";
        return false;
    }

    // 2. 检查输入图像
    const size_t srcYSize =
        static_cast<size_t>(width) * height;

    const size_t srcSize = srcYSize + srcYSize / 2;

    if (!frame.data || frame.size != srcSize)
    {
        std::cerr << "Invalid NV12 frame\n";
        return false;
    }

    // 3. 检查 MPP 缓冲区容量
    const size_t dstYSize =
        static_cast<size_t>(horStride) * verStride;

    const size_t dstSize = dstYSize + dstYSize / 2;

    if (mpp_buffer_get_size(inputBuffer) < dstSize)
    {
        std::cerr << "MPP input buffer too small\n";
        return false;
    }

    // 4. 获取输入和输出内存地址
    const uint8_t* src = frame.data.get();

    uint8_t* dst = static_cast<uint8_t*>(
        mpp_buffer_get_ptr(inputBuffer)
    );

    if (!dst)
    {
        std::cerr << "Get MPP buffer pointer failed\n";
        return false;
    }

    // 5. 开始 CPU 缓存同步
    MPP_RET ret = mpp_buffer_sync_begin(inputBuffer);

    if (ret != MPP_OK)
    {
        std::cerr << "Buffer sync begin failed: "
                  << ret << '\n';
        return false;
    }

    // 6. 获取 Y 和 UV 平面的起始地址
    const uint8_t* srcY = src;
    const uint8_t* srcUV = src + srcYSize;

    uint8_t* dstY = dst;
    uint8_t* dstUV = dst + dstYSize;

    // 7. 复制有效图像数据
    if (width == horStride)
    {
        // 水平方向没有填充，可以整平面复制
        std::memcpy(dstY, srcY, srcYSize);

        std::memcpy(dstUV, srcUV, srcYSize / 2);
    }
    else
    {
        // 水平方向存在填充，逐行复制 Y 平面
        for (int i = 0; i < height; ++i)
        {
            uint8_t* row =
                dstY + static_cast<size_t>(i) * horStride;

            std::memcpy(
                row,
                srcY + static_cast<size_t>(i) * width,
                width
            );

            // 填充右侧空白区域
            std::memset(
                row + width,
                16,
                horStride - width
            );
        }

        // 逐行复制 UV 平面
        for (int i = 0; i < height / 2; ++i)
        {
            uint8_t* row =
                dstUV + static_cast<size_t>(i) * horStride;

            std::memcpy(
                row,
                srcUV + static_cast<size_t>(i) * width,
                width
            );

            // 填充右侧空白区域
            std::memset(
                row + width,
                128,
                horStride - width
            );
        }
    }

    // 8. 填充垂直方向的对齐区域
    if (verStride > height)
    {
        const size_t padding =
            static_cast<size_t>(verStride - height) * horStride;

        // Y 平面补齐
        std::memset(
            dstY + static_cast<size_t>(height) * horStride,
            16,
            padding
        );

        // UV 平面补齐
        std::memset(
            dstUV + static_cast<size_t>(height / 2) * horStride,
            128,
            padding / 2
        );
    }

    // 9. 结束 CPU 缓存同步
    ret = mpp_buffer_sync_end(inputBuffer);

    if (ret != MPP_OK)
    {
        std::cerr << "Buffer sync end failed: "
                  << ret << '\n';
        return false;
    }

    return true;
}

bool MppEncoder::encode(const CameraFrame& frame,std::vector<uint8_t>& output)
{
    // 1. 清空上一次的编码数据
    output.clear();
    if (finished)
    {
        std::cerr << "MPP encoder already finished\n";
        return false;
    }
    // 2. 检查编码器状态
    if (!initialized || !ctx || !mpi || !inputBuffer)
    {
        std::cerr << "MPP encoder not initialized\n";
        return false;
    }

    // 3. 将 NV12 图像复制到 MPP 输入缓冲区
    if (!copyFrame(frame))
    {
        std::cerr << "Copy frame failed\n";
        return false;
    }

    // 4. 创建 MppFrame
    MppFrame mppFrame = nullptr;

    MPP_RET ret = mpp_frame_init(&mppFrame);

    if (ret != MPP_OK)
    {
        std::cerr << "mpp_frame_init failed: "
                  << ret << '\n';
        return false;
    }

    // 5. 设置图像参数
    mpp_frame_set_width(mppFrame, width);
    mpp_frame_set_height(mppFrame, height);

    mpp_frame_set_hor_stride(mppFrame, horStride);
    mpp_frame_set_ver_stride(mppFrame, verStride);

    mpp_frame_set_fmt(mppFrame, MPP_FMT_YUV420SP);

    // 6. 设置时间戳，单位为微秒
    const int64_t pts =
        frameIndex * 1000000LL / config.fps;

    mpp_frame_set_pts(mppFrame, pts);

    // 7. 当前为普通视频帧
    mpp_frame_set_eos(mppFrame, 0);

    // 8. 关联输入缓冲区
    mpp_frame_set_buffer(mppFrame, inputBuffer);

    // 9. 提交图像给硬件编码器
    ret = mpi->encode_put_frame(ctx, mppFrame);

    // 释放本地 MppFrame 描述对象
    mpp_frame_deinit(&mppFrame);

    if (ret != MPP_OK)
    {
        std::cerr << "encode_put_frame failed: "
                  << ret << '\n';
        return false;
    }

    ++frameIndex;

    // 10. 获取编码后的数据
    bool endOfImage = false;

    do
    {
        MppPacket packet = nullptr;

        ret = mpi->encode_get_packet(ctx, &packet);

        if (ret != MPP_OK || !packet)
        {
            std::cerr << "encode_get_packet failed: "
                      << ret << '\n';

            if (packet)
                mpp_packet_deinit(&packet);

            output.clear();

            // 已经提交输入，无法确认编码器是否使用完缓冲区
            release();
            return false;
        }

        // 自动释放本次取得的 packet
        struct PacketGuard
        {
            MppPacket& packet;

            ~PacketGuard()
            {
                mpp_packet_deinit(&packet);
            }
        } guard{packet};

        // 11. 获取码流地址和长度
        const uint8_t* data =
            static_cast<const uint8_t*>(
                mpp_packet_get_pos(packet)
            );

        const size_t length =
            mpp_packet_get_length(packet);

        // 12. 判断当前帧是否已经输出完成
        if (mpp_packet_is_partition(packet))
        {
            endOfImage = mpp_packet_is_eoi(packet);
        }
        else
        {
            endOfImage = true;
        }

        // 13. 复制编码数据
        if (length > 0)
        {
            if (!data)
            {
                std::cerr << "Invalid packet data\n";

                output.clear();
                release();
                return false;
            }

            output.insert(
                output.end(),
                data,
                data + length
            );
        }

    } while (!endOfImage);

    return true;
}

bool MppEncoder::flush(std::vector<uint8_t>& output)
{
    // 1. 清空输出数据
    output.clear();

    // 2. 检查编码器状态
    if (!initialized || !ctx || !mpi)
    {
        std::cerr << "MPP encoder not initialized\n";
        return false;
    }

    // 3. 避免重复发送 EOS
    if (finished)
    {
        return true;
    }

    // 4. 创建结束帧
    MppFrame eosFrame = nullptr;

    MPP_RET ret = mpp_frame_init(&eosFrame);

    if (ret != MPP_OK)
    {
        std::cerr << "Init EOS frame failed: "
                  << ret << '\n';
        return false;
    }

    // 5. 设置图像属性
    mpp_frame_set_width(eosFrame, width);
    mpp_frame_set_height(eosFrame, height);

    mpp_frame_set_hor_stride(eosFrame, horStride);
    mpp_frame_set_ver_stride(eosFrame, verStride);

    mpp_frame_set_fmt(eosFrame, MPP_FMT_YUV420SP);

    // 6. 设置 EOS，不携带图像数据
    mpp_frame_set_eos(eosFrame, 1);
    mpp_frame_set_buffer(eosFrame, nullptr);

    // 7. 提交结束帧
    ret = mpi->encode_put_frame(ctx, eosFrame);

    mpp_frame_deinit(&eosFrame);

    if (ret != MPP_OK)
    {
        std::cerr << "Send EOS frame failed: "
                  << ret << '\n';
        return false;
    }

    // EOS 已提交，禁止继续编码
    finished = true;

    // 8. 循环获取剩余码流
    bool eos = false;

    while (!eos)
    {
        MppPacket packet = nullptr;

        ret = mpi->encode_get_packet(ctx, &packet);

        if (ret != MPP_OK || !packet)
        {
            std::cerr << "Get EOS packet failed: "
                      << ret << '\n';

            if (packet)
                mpp_packet_deinit(&packet);

            output.clear();
            release();
            return false;
        }

        // 自动释放当前 packet
        struct PacketGuard
        {
            MppPacket& packet;

            ~PacketGuard()
            {
                mpp_packet_deinit(&packet);
            }
        } guard{packet};

        // 9. 获取码流地址和长度
        const uint8_t* data =
            static_cast<const uint8_t*>(
                mpp_packet_get_pos(packet)
            );

        const size_t length =
            mpp_packet_get_length(packet);

        // 10. 判断是否收到输出 EOS
        eos = mpp_packet_get_eos(packet);

        // 11. 保存剩余编码数据
        if (length > 0)
        {
            if (!data)
            {
                std::cerr << "Invalid EOS packet data\n";

                output.clear();
                release();
                return false;
            }

            output.insert(
                output.end(),
                data,
                data + length
            );
        }
    }

    return true;
}

