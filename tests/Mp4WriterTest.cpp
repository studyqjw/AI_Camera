#ifdef NDEBUG
#undef NDEBUG
#endif
#include "recording/Mp4Writer.hpp"
#include <cassert>
#include <csignal>
#include <fstream>

// 输入为带 AUD 的 320x240 Annex B 单 GOP 样片，30 帧，无 B 帧。
int main(int argc, char** argv)
{
    assert(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{file}, {});
    std::vector<size_t> offsets;
    size_t sps = 0, end = 0;
    bool foundPps = false;
    for (size_t i = 2; i + 1 < bytes.size(); ++i) {
        if (bytes[i-2] || bytes[i-1] || bytes[i] != 1) continue;
        auto pos = i >= 3 && !bytes[i-3] ? i-3 : i-2;
        int type = bytes[i+1] & 31;
        if (type == 9) offsets.push_back(pos);
        if (foundPps && !end) end = pos;
        if (type == 7 && !foundPps) sps = pos;
        if (type == 8) foundPps = true;
    }
    assert(sps && end > sps);
    std::vector<uint8_t> header(bytes.begin()+sps, bytes.begin()+end);
    assert(offsets.size() == 30);
    offsets.push_back(bytes.size());

    CameraConfig camera;
    camera.width = 320;
    camera.height = 240;
    camera.fps = 25;
    RecordingConfig cfg;
    cfg.path = "clip.mp4";
    cfg.segmentSeconds = 2;
    auto send = [&](Mp4Writer& writer, int count) {
        assert(writer.open(header));
        for (int n = 0; n < count; ++n) {
            int i = n % 30;
            assert(writer.write({bytes.begin()+offsets[i], bytes.begin()+offsets[i+1]}));
        }
    };
    Mp4Writer segmented(cfg, camera);
    send(segmented, 95);
    assert(segmented.close());
    cfg.segmentSeconds = 0;
    cfg.path = "clip-000001.mp4";
    Mp4Writer conflict(cfg, camera);
    assert(!conflict.open(header));
    cfg.path = "interrupted.mp4";
    Mp4Writer interrupted(cfg, camera);
    send(interrupted, 65);
    std::raise(SIGKILL);
}
