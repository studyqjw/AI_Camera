#ifdef V1_FFMPEG
#include "network/FFmpegStreamOutput.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}
#include <atomic>
#include "core/PipelineStats.hpp"
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>

namespace {
using Clock = std::chrono::steady_clock;
using Bytes = std::vector<uint8_t>;
constexpr AVRational micros{1, 1000000};

bool isIdr(const Bytes& bytes)
{
    for (size_t i = 2; i + 1 < bytes.size(); ++i)
        if (!bytes[i-2] && !bytes[i-1] && bytes[i] == 1 && (bytes[i+1] & 31) == 5)
            return true;
    return false;
}

struct Frame {
    Bytes bytes;
    int64_t timeUs;
    bool key;
};
using SharedPacket = std::shared_ptr<const Frame>;

// 每个目标独占复用器和发送线程，编码线程只入队。
class Publisher {
    const EncoderConfig config;
    const std::string url;
    const bool rtsp;
    const Bytes& header;
    PipelineStats::Publisher* metrics;
    std::thread worker;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<SharedPacket> pending;
    bool needIdr = true;
    std::atomic<bool> stopping{false};
    Clock::time_point deadline{};
    AVFormatContext* mux = nullptr;
    AVStream* video = nullptr;
    int64_t origin = 0;
    int64_t previous = -1;

    static int interrupt(void* opaque)
    {
        auto& self = *static_cast<Publisher*>(opaque);
        return self.stopping || Clock::now() >= self.deadline;
    }

    void disconnect()
    {
        if (!mux) return;
        if (mux->pb && !(mux->oformat->flags & AVFMT_NOFILE))
            avio_closep(&mux->pb);
        avformat_free_context(mux);
        mux = nullptr;
        video = nullptr;
    }

    int connect(int64_t start)
    {
        int ret = avformat_alloc_output_context2(&mux, nullptr, rtsp ? "rtsp" : "flv", url.c_str());
        if (ret < 0) return ret;
        mux->interrupt_callback = {interrupt, this};
        mux->flags |= AVFMT_FLAG_FLUSH_PACKETS;
        video = avformat_new_stream(mux, nullptr);
        if (!video) return AVERROR(ENOMEM);
        video->time_base = {1, 90000};
        video->avg_frame_rate = {config.fps, 1};
        auto* par = video->codecpar;
        par->codec_type = AVMEDIA_TYPE_VIDEO;
        par->codec_id = AV_CODEC_ID_H264;
        par->width = config.width;
        par->height = config.height;
        par->bit_rate = config.bitrate;
        par->extradata = static_cast<uint8_t*>(av_mallocz(header.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!par->extradata) return AVERROR(ENOMEM);
        std::memcpy(par->extradata, header.data(), header.size());
        par->extradata_size = static_cast<int>(header.size());

        // RTSP 复用器自行建立连接。RTMP 由 AVIO 打开，FLV 复用器封装。
        if (!(mux->oformat->flags & AVFMT_NOFILE))
        {
            ret = avio_open2(&mux->pb, url.c_str(), AVIO_FLAG_WRITE,
                             &mux->interrupt_callback, nullptr);
            if (ret < 0) return ret;
        }
        AVDictionary* options = nullptr;
        if (rtsp) av_dict_set(&options, "rtsp_transport", "tcp", 0);
        else av_dict_set(&options, "flvflags", "no_duration_filesize", 0);
        ret = avformat_write_header(mux, &options);
        av_dict_free(&options);
        origin = start;
        previous = -1;
        return ret;
    }

    int send(const Frame& frame)
    {
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) return AVERROR(ENOMEM);
        int ret = av_new_packet(pkt, static_cast<int>(frame.bytes.size()));
        if (ret >= 0)
        {
            std::memcpy(pkt->data, frame.bytes.data(), frame.bytes.size());
            pkt->stream_index = video->index;
            // 当前 MPP 为无 B 帧的实时编码。以单调时钟保留丢帧造成的时间间隔。
            int64_t ts = av_rescale_q(frame.timeUs - origin, micros, video->time_base);
            if (ts <= previous) ts = previous + 1;
            previous = pkt->pts = pkt->dts = ts;
            pkt->duration = av_rescale_q(1, AVRational{1, config.fps}, video->time_base);
            if (frame.key) pkt->flags |= AV_PKT_FLAG_KEY;
            ret = av_interleaved_write_frame(mux, pkt);
            if (ret >= 0 && mux->pb && mux->pb->error < 0) ret = mux->pb->error;
        }
        av_packet_free(&pkt);
        return ret;
    }

    void run()
    {
        while (!stopping)
        {
            SharedPacket frame;
            {
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait(lock, [&]{ return stopping || !pending.empty(); });
                if (stopping) break;
                frame = std::move(pending.front());
                pending.pop_front();
            }
            deadline = Clock::now() + std::chrono::seconds(3);
            int ret = 0;
            if (!mux)
            {
                if (!frame->key) continue;
                ret = connect(frame->timeUs);
                if (ret >= 0 && metrics) metrics->connections.add();
                if (ret >= 0) std::cerr << (rtsp ? "RTSP" : "RTMP") << " publishing started\n";
            }
            if (ret >= 0) ret = send(*frame);
            if (metrics) (ret >= 0 ? metrics->sent : metrics->errors).add();
            if (ret < 0)
            {
                disconnect();
                if (stopping) break;
                char reason[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(ret, reason, sizeof(reason));
                std::cerr << (rtsp ? "RTSP" : "RTMP") << " failed: " << reason << ", retry in 3s\n";
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait_for(lock, std::chrono::seconds(3), [&]{ return stopping.load(); });
                if (metrics) metrics->discarded.add(pending.size());
                pending.clear();
                needIdr = true;
            }
        }
        if (mux) av_write_trailer(mux);
        disconnect();
    }

public:
    Publisher(const EncoderConfig& sub, const std::string& target, bool isRtsp, const Bytes& h, PipelineStats::Publisher* metrics)
        : config(sub), url(target), rtsp(isRtsp), header(h), metrics(metrics)
    {
        worker = std::thread(&Publisher::run, this);
    }
    ~Publisher()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        worker.join();
        if (metrics) metrics->discarded.add(pending.size());
    }
    void enqueue(const SharedPacket& frame)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (pending.size() >= 15)
        {
            if (metrics) metrics->discarded.add(pending.size());
            pending.clear();
            needIdr = true;
        }
        if (needIdr && !frame->key) {
            if (metrics) metrics->discarded.add();
            return;
        }
        needIdr = false;
        pending.push_back(frame);
        ready.notify_one();
    }
};
}

struct FFmpegStreamOutput::Impl {
    EncoderConfig sub;
    std::string rtsp, rtmp;
    PipelineStats* stats;
    Bytes header;
    std::vector<std::unique_ptr<Publisher>> publishers;
};

FFmpegStreamOutput::FFmpegStreamOutput(const EncoderConfig& sub, std::string rtsp, std::string rtmp, PipelineStats* stats)
    : impl(new Impl{sub, std::move(rtsp), std::move(rtmp), stats, {}, {}}) {}
FFmpegStreamOutput::~FFmpegStreamOutput() = default;

bool FFmpegStreamOutput::open(const Bytes& header)
{
    if (header.empty() || header.size() > INT_MAX || !impl->publishers.empty() ||
        impl->sub.fps <= 0) return false;
    impl->header = header;
    auto add = [&](const std::string& url, bool rtsp) {
        if (url.empty()) return;
        if (url.find(rtsp ? "rtsp://" : "rtmp://") != 0)
        {
            std::cerr << "Invalid " << (rtsp ? "RTSP" : "RTMP") << " URL scheme\n";
            return;
        }
        auto* metrics = impl->stats ? (rtsp ? &impl->stats->network.rtsp : &impl->stats->network.rtmp) : nullptr;
        impl->publishers.emplace_back(std::make_unique<Publisher>(impl->sub, url, rtsp, impl->header, metrics));
    };
    add(impl->rtsp, true);
    add(impl->rtmp, false);
    return !impl->publishers.empty();
}

bool FFmpegStreamOutput::write(const Bytes& bytes)
{
    if (impl->publishers.empty() || bytes.size() > INT_MAX) return false;
    if (bytes.empty()) return true;
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now().time_since_epoch()).count();
    SharedPacket frame = std::make_shared<Frame>(Frame{bytes, now, isIdr(bytes)});
    for (auto& publisher : impl->publishers) publisher->enqueue(frame);
    return true;
}

bool FFmpegStreamOutput::close() noexcept
{
    impl->publishers.clear();
    return true;
}
#endif
