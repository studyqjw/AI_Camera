#pragma once
#include "common/AppConfig.hpp"
#include <memory>
struct AVFormatContext;

// PCM 采集跨段持续运行。AAC 编码器按文件创建，每段从 PTS 0 开始。
class AudioTrack {
public:
    explicit AudioTrack(const RecordingConfig& settings, const EncoderConfig& video);
    ~AudioTrack();
    int begin(AVFormatContext* mux);
    int advance(int64_t originUs, int64_t elapsedUs, bool finalize) noexcept;
    bool healthy() const;
private:
    struct State;
    std::unique_ptr<State> state;
};
