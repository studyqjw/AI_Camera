#ifdef NDEBUG
#undef NDEBUG
#endif
#include "common/AppConfig.hpp"
#include <cassert>
#include <cstdlib>
#include <stdexcept>

static void setOption(const char* key, const char* value)
{
#ifdef _WIN32
    assert(_putenv_s(key, value) == 0);
#else
    assert(setenv(key, value, 1) == 0);
#endif
}

int main()
{
    for (auto key : {"V1_CAMERA_WIDTH", "V1_CAMERA_HEIGHT", "V1_CAMERA_FPS", "V1_CAMERA_FORMAT",
                     "V1_RECORD_BITRATE", "V1_NETWORK_BITRATE", "V1_RECORD_GOP",
                     "V1_RECORD_WIDTH", "V1_RECORD_HEIGHT", "V1_SEGMENT_SECONDS",
                     "V1_MAX_SEGMENTS", "V1_MIN_FREE_MIB", "V1_EVENT_MODE",
                     "V1_PRE_SECONDS", "V1_POST_SECONDS", "V1_PRE_BUFFER_MIB",
                     "V1_AUDIO_DEVICE", "V1_AUDIO_BITRATE", "V1_OSD", "V1_OSD_ID",
                     "V1_OSD_GPS", "V1_OSD_TEXT"})
        setOption(key, "");
    const char* args[] = {"app", "/dev/video2", "capture.h264", "0", "extra"};
    auto cfg = loadConfig(1, args);
    assert(cfg.statsEnabled);
    assert(cfg.camera.device == "/dev/video11" && cfg.frameLimit == 300);
    assert(cfg.camera.format == "AUTO");
    assert(cfg.recording.path == "test.h264");
    auto file = cfg.recording.encoder(cfg.camera);
    auto net = cfg.network.encoder(cfg.camera);
    assert(file.width == 640 && file.height == 480 && file.fps == 30);
    assert(file.bitrate == 4000000 && file.gop == 60);
    assert(net.width == 640 && net.height == 480 && net.fps == 30);
    assert(net.bitrate == 4000000 && net.gop == 30);
    assert(cfg.ai.workers == 3 && cfg.ai.overlayMaxAge.count() == 200);
    assert(cfg.ai.reportMaxAge.count() == 2000);

    cfg = loadConfig(4, args);
    assert(cfg.camera.device == args[1] && cfg.recording.path == args[2]);
    assert(cfg.frameLimit == 0 && !cfg.recording.enabled);
    assert(cfg.network.rtspUrl == "live" && cfg.network.rtmpUrl == "push");
    assert(cfg.ai.model == "model.rknn" && cfg.ai.probe && !cfg.ai.overlay);

    cfg.camera.fps = 25;
    cfg.camera.width = 1280;
    cfg.camera.height = 720;
    cfg.recording.outputSize = RecordingConfig::Size{320, 240};
    cfg.recording.bitrate = 1000000;
    file = cfg.recording.encoder(cfg.camera);
    net = cfg.network.encoder(cfg.camera);
    assert(file.width == 320 && file.height == 240 && file.fps == 25);
    assert(file.bitrate == 1000000 && file.gop == 60);
    assert(net.width == 1280 && net.height == 720 && net.fps == 25);
    assert(net.bitrate == 4000000 && net.gop == 25);

    auto invalid = [&](int count) {
        try { loadConfig(count, args); }
        catch (const std::invalid_argument&) { return true; }
        return false;
    };
    assert(invalid(5));
    setOption("V1_RECORD_BITRATE", "8000000");
    setOption("V1_RECORD_GOP", "90");
    setOption("V1_CAMERA_FPS", "25");
    cfg = loadConfig(1, args);
    assert(cfg.network.bitrate == 4000000);
    setOption("V1_NETWORK_BITRATE", "1500000");
    cfg = loadConfig(1, args);
    file = cfg.recording.encoder(cfg.camera);
    net = cfg.network.encoder(cfg.camera);
    assert(file.bitrate == 8000000 && file.gop == 90);
    assert(net.bitrate == 1500000 && net.gop == 25);
    for (auto key : {"V1_RECORD_BITRATE", "V1_NETWORK_BITRATE", "V1_RECORD_GOP"}) {
        for (auto value : {"0", "-1", "4M", "2147483648"}) {
            setOption(key, value);
            assert(invalid(1));
        }
        setOption(key, "");
    }
    for (auto value : {"1", "2147483647"}) {
        setOption("V1_NETWORK_BITRATE", value);
        assert(invalid(1));
    }
    setOption("V1_NETWORK_BITRATE", "");
    assert(!invalid(1));
    setOption("V1_CAMERA_WIDTH", "3840");
    setOption("V1_CAMERA_HEIGHT", "2160");
    setOption("V1_CAMERA_FORMAT", "NV12");
    setOption("V1_RECORD_WIDTH", "1920");
    assert(invalid(1));
    for (auto height : {"1079", "2162", "0"}) {
        setOption("V1_RECORD_HEIGHT", height);
        assert(invalid(1));
    }
    setOption("V1_RECORD_HEIGHT", "1080");
    cfg = loadConfig(1, args);
    file = cfg.recording.encoder(cfg.camera);
    net = cfg.network.encoder(cfg.camera);
    assert(file.width == 1920 && file.height == 1080);
    assert(net.width == 3840 && net.height == 2160);
    assert(cfg.camera.format == "NV12");
    setOption("V1_SEGMENT_SECONDS", "60");
    assert(invalid(3));
    args[2] = "incident.mp4";
    cfg = loadConfig(3, args);
    assert(cfg.recording.mp4() && cfg.recording.segmentSeconds == 60);
    args[2] = "incident.MP4";
    assert(loadConfig(3, args).recording.mp4());
    setOption("V1_SEGMENT_SECONDS", "-1");
    assert(invalid(3));
    setOption("V1_SEGMENT_SECONDS", "0");
    assert(loadConfig(3, args).recording.segmentSeconds == 0);
    setOption("V1_MAX_SEGMENTS", "5");
    assert(invalid(3));
    setOption("V1_SEGMENT_SECONDS", "10");
    setOption("V1_MIN_FREE_MIB", "128");
    setOption("V1_PRE_SECONDS", "3");
    assert(invalid(3));
    setOption("V1_EVENT_MODE", "1");
    setOption("V1_POST_SECONDS", "4");
    cfg = loadConfig(3, args);
    assert(cfg.recording.maxSegments == 5 && cfg.recording.minFreeMiB == 128);
    assert(cfg.recording.eventMode && cfg.recording.preSeconds == 3 && cfg.recording.postSeconds == 4);
    setOption("V1_AUDIO_DEVICE", "plughw:0,0");
    setOption("V1_AUDIO_BITRATE", "1");
    assert(invalid(3));
    setOption("V1_AUDIO_BITRATE", "128000");
    setOption("V1_OSD", "1");
    setOption("V1_OSD_ID", "RK-01");
    cfg = loadConfig(3, args);
    assert(cfg.recording.audioDevice == "plughw:0,0" && cfg.recording.audioBitrate == 128000);
    assert(cfg.recording.osd && cfg.recording.deviceId == "RK-01");
    for (auto text : {"", "-1", "12x", "18446744073709551616"}) {
        args[3] = text;
        assert(invalid(4));
    }
}
