#pragma once
#include "common/AppConfig.hpp"
#include "core/FrameQueues.hpp"
#include <atomic>
#include <thread>
#include <string>

class PipelineStats;

// 独立子码流。环境变量未设置时不创建线程。
class NetworkBranch
{
public:
    explicit NetworkBranch(const CameraConfig& camera, const NetworkConfig& network, PipelineStats* stats = nullptr);
    ~NetworkBranch();
    void submit(SharedFrame nv12);
private:
    void substreamLoop(EncoderConfig sub, std::string publish, std::string target);
    PipelineStats* stats;
    SharedFrameQueue queue;
    std::atomic<bool> active{false};
    std::thread worker;
};
