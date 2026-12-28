#include "recording/RecordingBranch.hpp"
#include "recording/Osd.hpp"
#include <cstring>
#include "hardware/MppEncoder.hpp"
#include "hardware/RgaProcessor.hpp"
#include <iostream>
#include "core/PipelineStats.hpp"
#include <utility>

namespace {
// 每次运行单独管理已打开的输出，初始化失败或异常退出时也要关闭。
class OutputSession
{
public:
    explicit OutputSession(const std::vector<VideoOutput*>& sinks) : sinks(sinks) {}
    ~OutputSession() { close(); }

    bool open(const std::vector<uint8_t>& header)
    {
        for (auto* sink : sinks)
        {
            if (!sink->open(header))
                return false;
            ++opened;
        }
        return true;
    }

    bool send(const std::vector<uint8_t>& bytes, int64_t timestamp)
    {
        if (bytes.empty())
            return true;
        for (auto* sink : sinks)
            if (!sink->writeAt(bytes, timestamp))
                return false;
        return true;
    }

    bool close() noexcept
    {
        bool ok = true;
        while (opened)
            if (!sinks[--opened]->close())
                ok = false;
        return ok;
    }

private:
    const std::vector<VideoOutput*>& sinks;
    size_t opened = 0;
};
}

RecordingBranch::RecordingBranch(const CameraConfig& camera, const RecordingConfig& recording,
                                 const std::vector<VideoOutput*>& outputs,
                                 std::function<void()> requestStop, PipelineStats* stats)
    : camera(camera), config(recording.encoder(camera)), settings(recording), outputs(outputs), requestStop(std::move(requestStop)),
      stats(stats), worker(&RecordingBranch::recordLoop, this)
{}

RecordingBranch::~RecordingBranch()
{
    join();
}

bool RecordingBranch::submit(SharedFrame frame)
{
    const bool ok = queue.push(std::move(frame), SharedFrameQueue::Full::Reject);
    if (stats) (ok ? stats->recording.accepted : stats->recording.rejected).add();
    return ok;
}

void RecordingBranch::close()
{
    queue.close();
}

void RecordingBranch::join()
{
    close();
    if (worker.joinable())
        worker.join();
}

bool RecordingBranch::finish()
{
    join();
    if (error)
        std::rethrow_exception(error);
    return success;
}

void RecordingBranch::recordLoop()
{
    try
    {
        success = recordFrames();
    }
    catch (...)
    {
        error = std::current_exception();
    }
    if (!success && stats) stats->recording.failures.add();
    if (requestStop)
        requestStop();
}

/*
    -录像业务逻辑
    -返回值：写入成功返回true，失败返回false
*/
bool RecordingBranch::recordFrames()
{
    //  1，等待第一帧录像数据
    auto frame = queue.pop();
    if (!frame)
        return false;

    RgaProcessor rga;
    MppEncoder encoder;
    std::vector<uint8_t> header, output;    //  header保存H.264 SPS/PPS；output保存编码后的H.264数据
    //  2.初始化编码器
    if (!encoder.init(config) || !encoder.getHeader(header))
    {
        std::cerr << "Failed to initialize H.264 encoder or read SPS/PPS\n";
        return false;
    }
    //  3.创建H.264视频输出会话
    OutputSession session(outputs);
    //  4.打开录像文件，并将 SPS/PPS 写入文件
    if (!session.open(header))
        return false;

    // 跨帧复用输出内存，分辨率相同时跳过缩放。
    CameraFrame resized{};
    const bool scale = camera.width != config.width ||
                       camera.height != config.height;

    
    int64_t timestamp = 0;
    auto send = [&] {
        if (output.empty()) return true;
        if (!timed(stats ? &stats->recording.write : nullptr, [&] { return session.send(output, timestamp); }))
            return false;
        if (stats) {
            stats->recording.packets.add();
            stats->recording.bytes.add(output.size());
        }
        return true;
    };
    uint64_t count = 0;
    bool failed = false;
    bool canFlush = true;
    std::exception_ptr processingError;
    try
    {
        while (frame)
        {
            const auto& nv12 = *frame;
            timestamp = nv12.capturedUs;
            if (scale && !timed(stats ? &stats->rga.resize : nullptr,
                                [&] { return rga.resizeNV12(nv12, resized, camera, config); }))
            {
                if (stats) stats->rga.failures.add();
                std::cerr << "RGA failed on camera frame " << nv12.sequence << '\n';
                failed = true;
                break;
            }

            // 同尺寸时先复制，避免修改 AI 和网络线程仍在读取的公共帧。
            if (settings.osd) {
                if (!scale) {
                    if (!resized.data || resized.size != nv12.size) {
                        resized.data.reset(new uint8_t[nv12.size]);
                        resized.size = nv12.size;
                    }
                    resized.sequence = nv12.sequence;
                    std::memcpy(resized.data.get(), nv12.data.get(), nv12.size);
                }
                drawOsd(resized, config, settings, nv12.wallSeconds);
            }
            // 编码或写入失败时不再向故障编码器或文件提交数据。
            canFlush = false;
            const bool encoded = timed(stats ? &stats->recording.encode : nullptr,
                                       [&] { return encoder.encode(scale || settings.osd ? resized : nv12, output); });
            if (encoded && stats) stats->recording.encoded.add();
            if (!encoded || !send())
            {
                std::cerr << "Encode or write failed on frame " << nv12.sequence << '\n';
                failed = true;
                break;
            }
            canFlush = true;
            ++count;
            frame.reset();
            frame = queue.pop();
        }
    }
    catch (...)
    {
        processingError = std::current_exception();
    }

    if (requestStop)
        std::exchange(requestStop, {})();

    // 正常停止或采集端中断后，先取完尾包再关闭文件。
    if (canFlush && (!encoder.flush(output) || !send()))
    {
        std::cerr << "Failed to drain encoder or write final packets\n";
        failed = true;
    }
    if (!session.close())
    {
        std::cerr << "Failed to finalize video output" << '\n';
        failed = true;
    }
    std::cout << "Submitted frames: " << count << '\n';
    if (processingError)
        std::rethrow_exception(processingError);
    return !failed && count != 0;
}
