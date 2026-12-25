#pragma once
#include "common/CameraFrame.hpp"
#include "common/AppConfig.hpp"
#include <optional>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

class PipelineStats;

namespace ai {
using Clock = std::chrono::steady_clock;
// 检测框使用原始采集图像的像素坐标。
struct Detection {
    int classId;
    float confidence;
    int left, top, right, bottom;
};

struct Input {
    SharedFrame nv12;
    int width, height;
    uint64_t ticket;
    Clock::time_point submitted;
};

struct Result {
    uint32_t sequence;
    uint64_t ticket;
    Clock::time_point submitted;
    std::vector<Detection> boxes;
};

struct Stats {
    uint64_t accepted = 0, replaced = 0, completed = 0, failed = 0;
};

class InferencePool {
public:
    // 每个线程独占一个推理实例，后续可在工厂内创建 RKNN 上下文。
    using Detector = std::function<std::vector<Detection>(const Input&)>;
    using Factory = std::function<Detector(unsigned worker)>;
    InferencePool(unsigned workers, const Factory& factory, PipelineStats* metrics = nullptr);
    ~InferencePool();
    bool submit(SharedFrame, const CameraConfig&);
    bool submit(const CameraFrame&, const CameraConfig&);
    std::shared_ptr<const Result> latest(std::chrono::milliseconds maxAge) const;
    Stats stats() const;
    void stop(); // 由拥有者调用，处理完最后一个等待任务后退出

private:
    void run(Detector detector);
    PipelineStats* metrics;
    mutable std::mutex mutex;
    std::condition_variable ready;
    std::optional<Input> pending;
    std::shared_ptr<const Result> result;
    std::vector<std::thread> threads;
    Stats counters;
    bool stopping = false;
};
}
