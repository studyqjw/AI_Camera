#ifdef V1_FFMPEG
#include "network/NetworkBranch.hpp"
#include "network/FFmpegStreamOutput.hpp"
#include "hardware/MppEncoder.hpp"
#include <utility>
#include "core/PipelineStats.hpp"
#include <iostream>
#include <stdexcept>

NetworkBranch::NetworkBranch(const CameraConfig& camera, const NetworkConfig& network, PipelineStats* stats)
    : stats(stats)
{
    if (network.rtspUrl.empty() && network.rtmpUrl.empty()) return;
    active = true;
    worker = std::thread(&NetworkBranch::substreamLoop, this, network.encoder(camera),
                         network.rtspUrl, network.rtmpUrl);
}

void NetworkBranch::substreamLoop(EncoderConfig sub, std::string publish, std::string target)
{
    try
    {
        MppEncoder encoder;
        FFmpegStreamOutput stream(sub, publish, target, stats);
        std::vector<uint8_t> header, bytes;
        if (!encoder.init(sub) || !encoder.getHeader(header) || !stream.open(header))
            throw std::runtime_error("Cannot start network output");

        while (auto frame = queue.pop())
        {
            const bool encoded = timed(stats ? &stats->network.encode : nullptr,
                                       [&] { return encoder.encode(*frame, bytes); });
            if (encoded && stats) stats->network.encoded.add();
            if (!encoded || !stream.write(bytes))
                throw std::runtime_error("Substream processing failed");
        }
        if (!encoder.flush(bytes) || !stream.write(bytes))
        {
            if (stats) stats->network.failures.add();
            std::cerr << "Substream flush failed\n";
        }
    }
    catch (const std::exception& e)
    {
        if (stats) stats->network.failures.add();
        std::cerr << "Network branch stopped: " << e.what() << '\n';
    }
    active = false;
    queue.close();

}

void NetworkBranch::submit(FramePool::SharedFrame nv12)
{
    if (!active) return;
    try
    {
        bool replaced = false;
        if (queue.push(std::move(nv12), SharedFrameQueue::Full::ReplaceOldest,
                       stats ? &replaced : nullptr) && stats) {
            stats->network.accepted.add();
            if (replaced) stats->network.replaced.add();
        }
    }
    catch (const std::bad_alloc&)
    {
        if (stats) stats->network.failures.add();
        active = false;
        queue.close();
        std::cerr << "Substream disabled: out of memory\n";
    }
}

NetworkBranch::~NetworkBranch()
{
    queue.close();
    if (worker.joinable()) worker.join();
}
#endif
