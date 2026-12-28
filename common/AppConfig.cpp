#include "common/AppConfig.hpp"
#include <charconv>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
std::string env(const char* key)
{
    const char* value = std::getenv(key);
    return value ? value : "";
}
}

AppConfig loadConfig(int argc, const char* const* argv)
{
    AppConfig config;
    if (argc > 1) config.camera.device = argv[1];
    if (argc > 2) config.recording.path = argv[2];
    if (argc > 3) 
    {
        std::string_view frames = argv[3];
        const auto end = frames.data() + frames.size();
        const auto result = std::from_chars(frames.data(), end, config.frameLimit);
        if (argc > 4 || result.ec != std::errc{} || result.ptr != end)
            throw std::invalid_argument("Usage: app [device [output.h264|output.mp4 [frame_count]]]");
    }
    auto positiveInt = [](const char* key, int& value) {
        const auto input = env(key);
        if (input.empty()) return;
        const auto end = input.data() + input.size();
        const auto parsed = std::from_chars(input.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value <= 0)
            throw std::invalid_argument(std::string("Invalid ") + key);
    };
    positiveInt("V1_CAMERA_WIDTH", config.camera.width);
    positiveInt("V1_CAMERA_HEIGHT", config.camera.height);
    positiveInt("V1_CAMERA_FPS", config.camera.fps);
    if (config.camera.width % 2 || config.camera.height % 2)
        throw std::invalid_argument("NV12 requires even camera dimensions");
    RecordingConfig::Size output{};
    positiveInt("V1_RECORD_WIDTH", output.width);
    positiveInt("V1_RECORD_HEIGHT", output.height);
    if (output.width || output.height) {
        if (!output.width || !output.height || output.width % 2 || output.height % 2 ||
            output.width > config.camera.width || output.height > config.camera.height)
            throw std::invalid_argument("Set V1_RECORD_WIDTH and V1_RECORD_HEIGHT together "
                                        "to positive even dimensions within the capture size");
        config.recording.outputSize = output;
    }
    const auto format = env("V1_CAMERA_FORMAT");
    if (!format.empty()) {
        if (format != "AUTO" && format != "NV12" && format != "YUYV")
            throw std::invalid_argument("V1_CAMERA_FORMAT must be AUTO, NV12 or YUYV");
        config.camera.format = format;
    }
    auto bitrate = [&](const char* key, int& value) {
        positiveInt(key, value);
        // MPP stores both CBR bounds in signed 32-bit fields.
        if (value * 15LL / 16 == 0 || value * 17LL / 16 > std::numeric_limits<std::int32_t>::max())
            throw std::invalid_argument(std::string("Invalid ") + key + " for MPP CBR");
    };
    bitrate("V1_RECORD_BITRATE", config.recording.bitrate);
    bitrate("V1_NETWORK_BITRATE", config.network.bitrate);
    positiveInt("V1_RECORD_GOP", config.recording.gop);
    auto& rec = config.recording;
    rec.audioDevice = env("V1_AUDIO_DEVICE");
    positiveInt("V1_AUDIO_BITRATE", rec.audioBitrate);
    if (rec.audioBitrate < 32000 || rec.audioBitrate > 320000)
        throw std::invalid_argument("V1_AUDIO_BITRATE must be 32000..320000");
    if (!rec.audioDevice.empty() && !rec.mp4())
        throw std::invalid_argument("V1_AUDIO_DEVICE requires MP4 output");
    rec.osd = env("V1_OSD") == "1";
    auto label = [](const char* key) {
        auto s = env(key);
        if (s.size() > 40 || s.find_first_not_of(
                " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-+.,:/_") != std::string::npos)
            throw std::invalid_argument(std::string("Invalid OSD label: ") + key);
        return s;
    };
    rec.deviceId = label("V1_OSD_ID");
    rec.gps = label("V1_OSD_GPS");
    rec.watermark = label("V1_OSD_TEXT");
    auto nonnegative = [&](const char* name, int& value) {
        if (env(name) != "0") positiveInt(name, value);
    };
    nonnegative("V1_SEGMENT_SECONDS", rec.segmentSeconds);
    nonnegative("V1_MAX_SEGMENTS", rec.maxSegments);
    nonnegative("V1_MIN_FREE_MIB", rec.minFreeMiB);
    nonnegative("V1_PRE_SECONDS", rec.preSeconds);
    nonnegative("V1_POST_SECONDS", rec.postSeconds);
    positiveInt("V1_PRE_BUFFER_MIB", rec.preBufferMiB);
    const auto mode = env("V1_EVENT_MODE");
    if (!mode.empty() && mode != "0" && mode != "1")
        throw std::invalid_argument("V1_EVENT_MODE must be 0 or 1");
    rec.eventMode = mode == "1";
    if ((rec.preSeconds || rec.postSeconds) && !rec.eventMode)
        throw std::invalid_argument("Pre/post recording requires V1_EVENT_MODE=1");
    if (rec.maxSegments && !rec.segmentSeconds)
        throw std::invalid_argument("V1_MAX_SEGMENTS requires V1_SEGMENT_SECONDS");
    if ((rec.segmentSeconds || rec.minFreeMiB || rec.eventMode) && !rec.mp4())
        throw std::invalid_argument("Segmentation, storage limits and events require a .mp4 output");
    config.statsEnabled = env("V1_STATS") == "1";
    config.recording.enabled = env("V1_RECORD") != "0";
    config.network.rtspUrl = env("V1_RTSP_URL");
    config.network.rtmpUrl = env("V1_RTMP_URL");
    config.ai.model = env("V1_AI_MODEL");
    config.ai.probe = env("V1_AI_PROBE") == "1";
    config.ai.overlay = env("V1_AI_OVERLAY") != "0";
    return config;
}
