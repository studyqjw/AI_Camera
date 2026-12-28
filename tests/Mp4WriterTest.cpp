#ifdef NDEBUG
#undef NDEBUG
#endif
#include "recording/Mp4Writer.hpp"
#include <cassert>
#include <csignal>
#include <fstream>
#include <chrono>
#include <thread>
#include <sys/statvfs.h>

// 模拟空间紧张，删除一段后恢复正常，不占用主机剩余空间。
static int pressure = 0;
extern "C" int __real_fstatvfs(int, struct statvfs*);
extern "C" int __wrap_fstatvfs(int fd, struct statvfs* stats)
{
    int rc = __real_fstatvfs(fd, stats);
    if (!rc && pressure) {
        stats->f_frsize = 4096;
        stats->f_blocks = 4096;
        stats->f_bavail = pressure == 1 ? 255 : 0;
        pressure = 0;
    }
    return rc;
}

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
    if (std::getenv("V1_TEST_AUDIO")) {
        auto av = cfg;
        av.audioDevice = "fixture";
        av.path = "audio.mp4";
        av.segmentSeconds = 1;
        av.eventMode = true;
        av.preSeconds = 1;
        std::atomic<bool> active{false};
        Mp4Writer writer(av, camera, &active);
        assert(writer.open(header));
        using namespace std::chrono;
        const auto base = steady_clock::now() + milliseconds(60);
        for (int n = 0; n < 65; ++n) {
            int i = n % 30;
            auto t = base + milliseconds(40*n + (n >= 15 ? 80 : 0));
            std::this_thread::sleep_until(t);
            active = n >= 12;
            assert(writer.writeAt({bytes.begin()+offsets[i], bytes.begin()+offsets[i+1]},
                                  duration_cast<microseconds>(t.time_since_epoch()).count()));
        }
        assert(writer.close());
        av.path = "long.mp4";
        av.segmentSeconds = 0;
        av.eventMode = false;
        Mp4Writer multi(av, camera);
        assert(multi.open(header));
        for (int n = 0; n < 65; ++n) {
            int i = n % 30;
            std::this_thread::sleep_for(milliseconds(40));
            assert(multi.write({bytes.begin()+offsets[i], bytes.begin()+offsets[i+1]}));
        }
        assert(multi.close());
    }
    {
        auto loop = cfg;
        loop.path = "loop.mp4";
        loop.maxSegments = 2;
        loop.segmentSeconds = 1;
        std::ofstream("loop-000001.mp4") << "untagged";
        std::ofstream("loop-000002.mp4.part") << "partial";
        Mp4Writer first(loop, camera);
        send(first, 65);
        assert(first.close());
        Mp4Writer restart(loop, camera);
        send(restart, 15);
        assert(restart.close());
        auto low = loop;
        low.minFreeMiB = 2147483647;
        Mp4Writer noSpace(low, camera);
        assert(!noSpace.open(header));
        assert(!noSpace.close());
        loop.path = "pressure.mp4";
        loop.maxSegments = 10;
        loop.minFreeMiB = 1;
        Mp4Writer initial(loop, camera);
        send(initial, 35);
        assert(initial.close());
        pressure = 2;
        Mp4Writer insufficient(loop, camera);
        assert(!insufficient.open(header));
        assert(std::ifstream("pressure-000001.mp4").good());
        pressure = 1;
        Mp4Writer reclaim(loop, camera);
        send(reclaim, 10);
        assert(reclaim.close());
    }
    {
        auto event = cfg;
        event.path = "event.mp4";
        event.segmentSeconds = 0;
        event.eventMode = true;
        event.preSeconds = event.postSeconds = 1;
        std::atomic<bool> active{false};
        Mp4Writer writer(event, camera, &active);
        assert(writer.open(header));
        for (int n = 0; n < 130; ++n) {
            active = (n >= 65 && n < 75) || (n >= 85 && n < 90);
            int i = n % 30;
            assert(writer.write({bytes.begin()+offsets[i], bytes.begin()+offsets[i+1]}));
        }
        assert(writer.close());
    }
    cfg.segmentSeconds = 0;
    cfg.path = "clip-000001.mp4";
    Mp4Writer conflict(cfg, camera);
    assert(!conflict.open(header));
    cfg.path = "interrupted.mp4";
    Mp4Writer interrupted(cfg, camera);
    send(interrupted, 65);
    std::raise(SIGKILL);
}
