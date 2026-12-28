#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

struct CameraConfig {
    std::string device = "/dev/video11";
    int width = 640;
    int height = 480;
    int fps = 30;
    std::string format = "AUTO";
};

// Resolved parameters for one H.264 stream.
struct EncoderConfig {
    int width, height, fps, bitrate, gop;
};

struct RecordingConfig {
    bool enabled = true;
    std::string path = "test.h264";
    struct Size { int width, height; };
    std::optional<Size> outputSize; // No override means no scaling.
    int bitrate = 4000000;
    int gop = 60;
    int segmentSeconds = 0;
    int maxSegments = 0;
    int minFreeMiB = 0;
    bool eventMode = false;
    int preSeconds = 0, postSeconds = 0;
    int preBufferMiB = 64;
    std::string audioDevice; // empty disables PCM capture
    int audioBitrate = 128000;
    bool osd = false;
    std::string deviceId, gps, watermark;
    bool mp4() const {
        const auto n = path.size();
        return n >= 4 && path[n-4] == '.' && (path[n-3] == 'm' || path[n-3] == 'M') &&
               (path[n-2] == 'p' || path[n-2] == 'P') && path[n-1] == '4';
    }

    EncoderConfig encoder(const CameraConfig& camera) const {
        auto size = outputSize.value_or(Size{camera.width, camera.height});
        return {size.width, size.height, camera.fps, bitrate, gop};
    }
};

struct NetworkConfig {
    std::string rtspUrl, rtmpUrl;
    int bitrate = 4000000;

    EncoderConfig encoder(const CameraConfig& camera) const {
        // Publish at capture size with one keyframe interval per second.
        return {camera.width, camera.height, camera.fps, bitrate, camera.fps};
    }
};

struct AIConfig {
    std::string model;
    bool probe = false;
    bool overlay = true;
    unsigned workers = 3;
    std::chrono::milliseconds overlayMaxAge{200};
    std::chrono::milliseconds reportMaxAge{2000};
};

struct AppConfig {
    bool statsEnabled = false;
    CameraConfig camera;
    RecordingConfig recording;
    NetworkConfig network;
    AIConfig ai;
    std::uint64_t frameLimit = 300;
};

AppConfig loadConfig(int argc, const char* const* argv);
