#ifdef NDEBUG
#undef NDEBUG
#endif
// 单独链接 VideoPipeline、RawFrameQueue、FramePool 和 InferencePool，模拟板端硬件。
#include "pipeline/VideoPipeline.hpp"
#include "recording/RecordingBranch.hpp"
#include "camera/Camera.hpp"
#include "core/PipelineStats.hpp"
#include "hardware/RgaProcessor.hpp"
#include "hardware/MppEncoder.hpp"
#include "ai/InferencePool.hpp"
#include "ai/Overlay.hpp"
#include "network/NetworkBranch.hpp"
#include <cassert>
#include <future>
#include <stdexcept>
#include <thread>

static int marked = 0;
static bool drawing = false;
NetworkBranch::NetworkBranch(const CameraConfig&, const NetworkConfig&, PipelineStats*) {}
NetworkBranch::~NetworkBranch() = default;
void NetworkBranch::submit(SharedFrame f)
{
    if (drawing) {
        assert(f->data[0]==145 && f->data[4]==54);
        ++marked;
    }
}

using namespace std::chrono_literals;

V4L2_Camera::V4L2_Camera(const std::string& device, const std::string& format, const CameraConfig&) {
    assert(format == "AUTO");
    pixelFormat = device == "isp" ? PixelFormat::NV12 : PixelFormat::YUYV;
}
V4L2_Camera::~V4L2_Camera() = default;
PixelFormat V4L2_Camera::get_format() const { return pixelFormat; }
std::optional<CameraFrame> V4L2_Camera::readFrame(int)
{
    std::this_thread::sleep_for(1ms);
    if (pixelFormat == PixelFormat::NV12) {
        assert(captureBuffer);
        CameraFrame frame{captureBuffer->take(6), 6, static_cast<uint32_t>(++rows)};
        frame.data[0] = uint8_t(frame.sequence);
        frame.data[5] = 177;
        return frame;
    }
    return CameraFrame{nullptr, 0, static_cast<uint32_t>(++rows)};
}
bool RgaProcessor::yuyvToNV12(const CameraFrame& src, CameraFrame& dst, const CameraConfig&) const
{
    assert(dst.size == 6);
    dst.sequence = src.sequence;
    dst.data[0] = uint8_t(src.sequence);
    return true;
}
bool RgaProcessor::resizeNV12(const CameraFrame&, CameraFrame&, const CameraConfig&, const EncoderConfig&) const
{ return false; }
static bool emitTail = false;
void MppEncoder::release() {}
bool MppEncoder::init(const EncoderConfig&) { return true; }
bool MppEncoder::getHeader(std::vector<uint8_t>&) { return true; }
bool MppEncoder::encode(const CameraFrame& f, std::vector<uint8_t>& out)
{
    if (f.size == 320*240*3/2) {
        assert(f.data[2*320+2] != 101);
        out = {42};
        return true;
    }
    assert(f.data[0] == (drawing ? 145 : uint8_t(f.sequence)));
    out = {f.data[0]};
    return true;
}
bool MppEncoder::flush(std::vector<uint8_t>& out) { out.clear(); if (emitTail) out.push_back(255); return true; }

struct Sink : VideoOutput {
    std::promise<void> release;
    int writes = 0;
    bool closed = false, fail = false;
    std::thread::id owner = std::this_thread::get_id();
    bool open(const std::vector<uint8_t>&) override { return true; }
    bool write(const std::vector<uint8_t>&) override {
        assert(owner != std::this_thread::get_id());
        if (!writes)
            assert(release.get_future().wait_for(3s) == std::future_status::ready);
        ++writes;
        return !fail;
    }
    bool close() noexcept override { closed = true; return true; }
};

struct ProbeOutput : VideoOutput {
    bool allowOpen = true, throwOnWrite = false;
    int closes = 0;
    std::vector<uint8_t> bytes;

    bool open(const std::vector<uint8_t>&) override { return allowOpen; }
    bool write(const std::vector<uint8_t>& packet) override {
        if (throwOnWrite) throw std::runtime_error("write error");
        bytes.insert(bytes.end(), packet.begin(), packet.end());
        return true;
    }
    bool close() noexcept override { ++closes; return true; }
};

int main()
{
    {
        AppConfig osd;
        osd.camera.width = 320;
        osd.camera.height = 240;
        osd.recording.osd = true;
        ProbeOutput probe;
        RecordingBranch branch(osd.camera, osd.recording, {&probe}, [] {});
        auto original = std::make_shared<CameraFrame>();
        original->size = 320*240*3/2;
        original->data.reset(new uint8_t[original->size]);
        std::fill_n(original->data.get(), original->size, 101);
        assert(branch.submit(original));
        branch.close();
        assert(branch.finish());
        assert(probe.bytes.size() == 1 && probe.bytes[0] == 42);
        assert(original->data[2*320+2] == 101);
    }
    AppConfig cfg;
    cfg.camera.width = cfg.camera.height = 2;
    std::atomic<bool> stop{false};
    {
        PipelineStats counters;
        VideoPipeline isp(cfg, &counters);
        int received = 0;
        isp.setFrameHandler([&](auto f, const auto&) {
            assert(f->size == 6 && f->data[5] == 177 && f->data[0] == uint8_t(f->sequence));
            ++received;
        });
        assert(isp.run("isp", 3, stop));
        assert(received == 3 && counters.rga.frames.get() == 0);
    }
    Sink sink;
    PipelineStats stats;
    VideoPipeline pipeline(cfg, &stats);
    SharedFrame held;
    ai::InferencePool aiPool(3, [](unsigned) {
        return [](const ai::Input& in) {
            std::this_thread::sleep_for(3ms);
            assert(in.nv12->data[0] == uint8_t(in.nv12->sequence));
            return std::vector<ai::Detection>{};
        };
    }, &stats);
    int seen = 0;
    pipeline.setFrameHandler([&](auto frame, const auto& config) {
        if (!held) held = frame;
        if (++seen == 20) sink.release.set_value();
        assert(aiPool.submit(frame, config));
    });
    assert(pipeline.run("mock", 10, stop) && seen == 10);
    pipeline.addOutput(sink);
    assert(pipeline.run("mock", 25, stop));
    assert(sink.writes == 25 && sink.closed && seen > 35);
    assert(stats.rga.frames.get() == uint64_t(seen));
    assert(stats.recording.accepted.get() == 25);
    assert(stats.recording.rejected.get() == uint64_t(seen - 35));
    assert(stats.recording.encoded.get() == 25 && stats.recording.packets.get() == 25);
    assert(stats.recording.bytes.get() == 25);
    assert(stats.pool.misses.get() == 0 && stats.pool.peak.get() <= stats.pool.capacity.get());
    assert(held->data[0] == uint8_t(held->sequence));
    drawing = true;
    pipeline.setOverlay([](FramePool& pool, auto frame, const auto& config) {
        return ai::overlay(pool,frame,config,{{0,.9f,0,0,2,2}});
    });
    assert(pipeline.run("mock", 5, stop));
    assert(marked>=5 && sink.writes==30);
    sink.fail = true;
    assert(!pipeline.run("mock", 0, stop));
    aiPool.stop();
    assert(stats.recording.failures.get() == 1);
    assert(stats.ai.completed.get() == aiPool.stats().completed);
    assert(stats.ai.replaced.get() == aiPool.stats().replaced);
    assert(stats.ai.accepted.get() == uint64_t(seen));
    assert(aiPool.stats().accepted == uint64_t(seen));

    drawing = false;
    ProbeOutput first, second;
    VideoPipeline multi(cfg);
    multi.addOutput(first);
    multi.addOutput(second);
    second.allowOpen = false;
    assert(!multi.run("mock", 0, stop));
    assert(first.closes == 1 && second.closes == 0);

    second.allowOpen = true;
    emitTail = true;
    assert(multi.run("mock", 3, stop));
    assert(first.bytes.size() == 4 && first.bytes.back() == 255);
    assert(first.bytes == second.bytes);

    first.throwOnWrite = true;
    try {
        multi.run("mock", 0, stop);
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(std::string(e.what()) == "write error");
    }
    assert(first.closes == 3 && second.closes == 2);
}
