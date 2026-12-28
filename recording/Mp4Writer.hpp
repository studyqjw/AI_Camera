#pragma once
#include "common/AppConfig.hpp"
#include "common/VideoOutput.hpp"
#include "recording/AudioTrack.hpp"
#include <atomic>
#include <deque>

struct AVFormatContext;

// 单录像线程使用。每次 write 对应一帧无 B 帧的 Annex B 码流。
class Mp4Writer final : public VideoOutput {
public:
    Mp4Writer(const RecordingConfig& recording, const CameraConfig& camera,
              const std::atomic<bool>* eventActive = nullptr);
    ~Mp4Writer() override { close(); }
    Mp4Writer(const Mp4Writer&) = delete;
    Mp4Writer& operator=(const Mp4Writer&) = delete;
    bool open(const std::vector<uint8_t>& header) override;
    bool write(const std::vector<uint8_t>& bytes) override;
    bool writeAt(const std::vector<uint8_t>& bytes, int64_t capturedUs) override;
    bool close() noexcept override;

private:
    bool begin();
    bool append(const std::vector<uint8_t>& bytes, bool key, int64_t capturedUs);
    void remember(const std::vector<uint8_t>& bytes, bool key, int64_t capturedUs);
    bool markSegment();
    enum class StorageCheck { Numbering, FreeSpace, Retention };
    bool manageStorage(StorageCheck check) noexcept;
    bool checkpoint();
    bool finish() noexcept;
    bool fail(const char* operation, int error) noexcept;
    const RecordingConfig recording;
    const EncoderConfig video;
    const std::atomic<bool>* eventActive;
    struct TimedFrame { std::vector<uint8_t> bytes; int64_t capturedUs; };
    using Gop = std::vector<TimedFrame>;
    std::unique_ptr<AudioTrack> audio;
    int64_t originUs = 0, elapsedUs = 0;
    std::deque<Gop> history;
    int64_t cachedFrames = 0, cachedBytes = 0, remaining = 0;
    std::vector<uint8_t> header;
    std::string path, partial;
    AVFormatContext* mux = nullptr;
    int fd = -1, directory = -1;
    int64_t frames = 0, index = 0;
    bool failed = false;
};
