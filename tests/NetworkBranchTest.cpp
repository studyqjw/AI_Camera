#ifdef NDEBUG
#undef NDEBUG
#endif
#include "network/NetworkBranch.hpp"
#include "network/FFmpegStreamOutput.hpp"
#include "hardware/MppEncoder.hpp"
#include "ai/Overlay.hpp"
#include <cassert>
#include "core/PipelineStats.hpp"
#include <cstring>

static const CameraFrame* expected;
static int sent, expectedWidth;

static void verify(const EncoderConfig& cfg) {
    assert(cfg.width==expectedWidth && cfg.height==(expectedWidth==640 ? 480 : 720));
    assert(cfg.bitrate==4000000 && cfg.gop==cfg.fps);
}
void MppEncoder::release() {}
bool MppEncoder::init(const EncoderConfig& cfg) { verify(cfg); return true; }
bool MppEncoder::getHeader(std::vector<uint8_t>&) { return true; }
bool MppEncoder::encode(const CameraFrame& f, std::vector<uint8_t>& bytes) {
    assert(&f==expected);
    bytes={1};
    return true;
}
bool MppEncoder::flush(std::vector<uint8_t>& bytes) { bytes.clear(); return true; }

struct FFmpegStreamOutput::Impl {};
FFmpegStreamOutput::FFmpegStreamOutput(const EncoderConfig& cfg, std::string a, std::string b, PipelineStats*) {
    verify(cfg);
    assert(a=="mock" && b=="mock");
}
FFmpegStreamOutput::~FFmpegStreamOutput() = default;
bool FFmpegStreamOutput::open(const std::vector<uint8_t>&) { return true; }
bool FFmpegStreamOutput::write(const std::vector<uint8_t>& bytes) {
    if (!bytes.empty()) ++sent;
    return true;
}
bool FFmpegStreamOutput::close() noexcept { return true; }

int main() {
    PipelineStats metrics;
    for (int width : {640,1280}) {
        const char* argv[] = {"app"};
        auto app = loadConfig(1, argv);
        auto& cfg = app.camera;
        expectedWidth = width;
        cfg.width=width;
        cfg.height=width==640 ? 480 : 720;
        app.recording.outputSize = RecordingConfig::Size{320, 240};
        app.recording.bitrate = 1000000;
        assert(app.recording.encoder(cfg).width == 320);
        FramePool pool(2,cfg.width*cfg.height*3/2);
        auto src=pool.acquire();
        std::memset(src->data.get(),128,src->size);
        auto marked=ai::overlay(pool,src,cfg,{{0,.96f,40,60,180,230}});
        expected=marked.get();
        NetworkBranch branch(cfg, app.network, &metrics);
        branch.submit(marked);
    }
    assert(sent==2);
    assert(metrics.network.accepted.get()==2 && metrics.network.encoded.get()==2);
    assert(metrics.network.rtsp.sent.get()==0 && metrics.network.rtmp.sent.get()==0);
}
