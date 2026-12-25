#include "common/AppConfig.hpp"
#include <charconv>
#include <cstdlib>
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
            throw std::invalid_argument("Usage: app [device [output.h264 [frame_count]]]");
    }
    config.statsEnabled = env("V1_STATS") == "1";
    config.recording.enabled = env("V1_RECORD") != "0";
    config.network.rtspUrl = env("V1_RTSP_URL");
    config.network.rtmpUrl = env("V1_RTMP_URL");
    config.ai.model = env("V1_AI_MODEL");
    config.ai.probe = env("V1_AI_PROBE") == "1";
    config.ai.overlay = env("V1_AI_OVERLAY") != "0";
    return config;
}
