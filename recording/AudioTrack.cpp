#include "recording/AudioTrack.hpp"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <dlfcn.h>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int rate = 48000, block = 480;
int64_t nowSamples()
{
    return std::chrono::duration_cast<std::chrono::duration<int64_t, std::ratio<1,rate>>>(
        Clock::now().time_since_epoch()).count();
}

// 仅启用音频时加载 ALSA，纯视频部署无需安装 libasound。
struct Pcm;
struct Alsa {
    void* lib = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
    Pcm* pcm = nullptr;
    int (*open)(Pcm**, const char*, int, int) = nullptr;
    int (*close)(Pcm*) = nullptr;
    int (*set_params)(Pcm*, int, int, unsigned, unsigned, int, unsigned) = nullptr;
    long (*readi)(Pcm*, void*, unsigned long) = nullptr;
    int (*recover)(Pcm*, int, int) = nullptr;
    int (*delay)(Pcm*, long*) = nullptr;
    const char* (*error)(int) = nullptr;
    template<class T> void load(T& fn, const char* symbol)
    {
        fn = reinterpret_cast<T>(dlsym(lib, symbol));
        if (!fn) throw std::runtime_error(symbol);
    }
    void start(const std::string& device)
    {
        if (!lib) throw std::runtime_error("ALSA requires libasound.so.2");
        load(open, "snd_pcm_open");
        load(close, "snd_pcm_close");
        load(set_params, "snd_pcm_set_params");
        load(readi, "snd_pcm_readi");
        load(recover, "snd_pcm_recover");
        load(delay, "snd_pcm_delay");
        load(error, "snd_strerror");
        constexpr int capture = 1, nonblock = 1, s16le = 2, interleaved = 3;
        int rc = open(&pcm, device.c_str(), capture, nonblock);
        if (rc >= 0) rc = set_params(pcm, s16le, interleaved, 2, rate, 1, 100000);
        if (rc < 0) throw std::runtime_error("ALSA " + device + ": " + error(rc));
    }
    ~Alsa() {
        if (pcm) close(pcm);
        if (lib) dlclose(lib);
    }
};
struct Chunk {
    int64_t start;
    int count;
    std::array<int16_t, block * 2> data;
};
}

struct AudioTrack::State {
    Alsa alsa;
    std::atomic<bool> stop{false}, broken{false};
    std::thread worker;
    std::mutex lock;
    std::condition_variable ready;
    std::deque<Chunk> history;
    int64_t keep = 0, sent = 0;
    int bitrate = 0;
    AVCodecContext* codec = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    AVFormatContext* mux = nullptr;
    AVStream* stream = nullptr;

    void reset() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
    }
    ~State() {
        stop = true;
        if (worker.joinable()) worker.join();
        reset();
    }

    void capture()
    {
        auto lastRead = Clock::now();
        int64_t next = nowSamples();
        while (!stop) {
            Chunk chunk{};
            long n = alsa.readi(alsa.pcm, chunk.data.data(), block);
            if (n <= 0) {
                if (n < 0 && n != -EAGAIN && alsa.recover(alsa.pcm, int(n), 1) < 0)
                    throw std::runtime_error(alsa.error(int(n)));
                if (Clock::now() - lastRead > std::chrono::seconds(2))
                    throw std::runtime_error("PCM capture timeout");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            lastRead = Clock::now();
            long queued = 0;
            if (alsa.delay(alsa.pcm, &queued) < 0) queued = 0;
            // 按驱动中尚未读取的帧数回推采样时刻。忽略小幅调度抖动。
            const int64_t observed = nowSamples() - std::clamp(queued, 0L, long(rate)) - n;
            if (observed > next + 2 * block || (queued > block && observed < next - 2 * block))
                next = observed;
            chunk.start = next;
            chunk.count = int(n);
            next += n;
            {
                std::lock_guard guard(lock);
                history.push_back(chunk);
                while (!history.empty() && history.front().start < next - keep)
                    history.pop_front();
            }
            ready.notify_one();
            // null 等虚拟 PCM 不会按硬件时钟阻塞。
            if (next > nowSamples())
                std::this_thread::sleep_until(Clock::time_point(
                    std::chrono::duration_cast<Clock::duration>(
                        std::chrono::duration<int64_t, std::ratio<1,rate>>(next))));
        }
    }

    // 将目标时间范围内的交错 S16LE 转换为 AAC 编码器使用的平面浮点。
    int fill(int64_t start, int count)
    {
        int rc = av_frame_make_writable(frame);
        if (rc < 0) return rc;
        auto l = reinterpret_cast<float*>(frame->data[0]);
        auto r = reinterpret_cast<float*>(frame->data[1]);
        std::fill_n(l, frame->nb_samples, 0.f);
        std::fill_n(r, frame->nb_samples, 0.f);
        std::unique_lock guard(lock);
        ready.wait_for(guard, std::chrono::milliseconds(35), [&] {
            return broken || (!history.empty() && history.back().start + history.back().count >= start + count);
        });
        if (broken) return AVERROR(EIO);
        while (!history.empty() && history.front().start + history.front().count <= start)
            history.pop_front();
        for (const auto& c : history) {
            if (c.start >= start + count) break;
            auto end = std::min(c.start + c.count, start + count);
            for (auto i = std::max(start, c.start); i < end; ++i) {
                l[i-start] = c.data[2*(i-c.start)] / 32768.f;
                r[i-start] = c.data[2*(i-c.start)+1] / 32768.f;
            }
        }
        return 0;
    }

    int encode(AVFrame* input)
    {
        int rc = avcodec_send_frame(codec, input);
        if (rc < 0) return rc;
        while ((rc = avcodec_receive_packet(codec, packet)) >= 0) {
            // 丢弃 AAC 编码器预热产生的负时间戳包。
            if (packet->pts >= 0) {
                av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
                packet->stream_index = stream->index;
                rc = av_write_frame(mux, packet);
            }
            av_packet_unref(packet);
            if (rc < 0) return rc;
        }
        return rc == AVERROR(EAGAIN) || rc == AVERROR_EOF ? 0 : rc;
    }
};

AudioTrack::AudioTrack(const RecordingConfig& settings, const EncoderConfig& video)
    : state(std::make_unique<State>())
{
    auto& s = *state;
    s.bitrate = settings.audioBitrate;
    const int64_t pre = settings.eventMode && settings.preSeconds ?
        int64_t(settings.preSeconds) + video.gop / video.fps + 1 : 0;
    if (pre > 300) throw std::invalid_argument("Audio pre-roll including GOP must fit 300s");
    s.keep = (pre + 5) * rate;
    s.alsa.start(settings.audioDevice);
    s.worker = std::thread([&s] {
        try { s.capture(); }
        catch (const std::exception& e) {
            std::fprintf(stderr, "ALSA capture: %s\n", e.what());
            s.broken = true;
            s.ready.notify_one();
        }
    });
}
AudioTrack::~AudioTrack() = default;
bool AudioTrack::healthy() const { return !state->broken; }

int AudioTrack::begin(AVFormatContext* mux)
{
    auto& s = *state;
    s.reset();
    s.sent = 0;
    s.mux = mux;
    auto encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encoder) return AVERROR_ENCODER_NOT_FOUND;
    auto ctx = s.codec = avcodec_alloc_context3(encoder);
    s.frame = av_frame_alloc();
    s.packet = av_packet_alloc();
    s.stream = avformat_new_stream(mux, nullptr);
    if (!ctx || !s.frame || !s.packet || !s.stream) return AVERROR(ENOMEM);
    ctx->bit_rate = s.bitrate;
    ctx->sample_rate = rate;
    ctx->sample_fmt = AV_SAMPLE_FMT_FLTP;
    ctx->time_base = s.stream->time_base = {1, rate};
    av_channel_layout_default(&ctx->ch_layout, 2);
    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    int rc = avcodec_open2(ctx, encoder, nullptr);
    if (rc < 0) return rc;
    rc = avcodec_parameters_from_context(s.stream->codecpar, ctx);
    if (rc < 0) return rc;
    s.frame->format = ctx->sample_fmt;
    s.frame->nb_samples = ctx->frame_size;
    s.frame->sample_rate = rate;
    av_channel_layout_default(&s.frame->ch_layout, 2);
    return av_frame_get_buffer(s.frame, 0);
}

int AudioTrack::advance(int64_t originUs, int64_t elapsedUs, bool finalize) noexcept
{
    auto& s = *state;
    const auto origin = av_rescale(originUs, rate, 1000000);
    const auto target = av_rescale(elapsedUs, rate, 1000000);
    while (s.sent < target) {
        int count = int(std::min<int64_t>(target - s.sent, s.frame->nb_samples));
        if (!finalize && count < s.frame->nb_samples) break;
        int rc = s.fill(origin + s.sent, count);
        if (rc < 0) return rc;
        s.frame->pts = s.sent;
        rc = s.encode(s.frame);
        if (rc < 0) return rc;
        s.sent += s.frame->nb_samples;
    }
    return finalize ? s.encode(nullptr) : 0;
}
