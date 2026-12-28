#include "recording/Mp4Writer.hpp"
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
}
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace {
// 直接写入独占打开的文件，保留 fd 以便在片段边界执行 fdatasync。
int writeBytes(void* opaque, const uint8_t* data, int size)
{
    int sent = 0;
    while (sent < size) {
        auto n = ::write(*static_cast<int*>(opaque), data + sent, size - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return AVERROR(n ? errno : EIO);
        sent += n;
    }
    return sent;
}

bool idr(const std::vector<uint8_t>& data)
{
    for (size_t i = 2; i + 1 < data.size(); ++i)
        if (!data[i-2] && !data[i-1] && data[i] == 1 && (data[i+1] & 31) == 5)
            return true;
    return false;
}
}

Mp4Writer::Mp4Writer(const RecordingConfig& recording, const CameraConfig& camera,
                     const std::atomic<bool>* eventActive)
    : recording(recording), video(recording.encoder(camera)), eventActive(eventActive) {}

bool Mp4Writer::fail(const char* operation, int error) noexcept
{
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(error, message, sizeof message);
    std::fprintf(stderr, "MP4 %s (%s): %s\n", operation, path.c_str(), message);
    failed = true;
    return false;
}

bool Mp4Writer::open(const std::vector<uint8_t>& bytes)
{
    if (directory >= 0 || bytes.empty() || bytes.size() > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE ||
        !recording.mp4() || video.fps <= 0 || (recording.eventMode && !eventActive))
        return false;
    header = bytes;
    path = recording.path;
    failed = false;
    index = 0;
    history.clear();
    cachedFrames = cachedBytes = remaining = 0;
    if (!recording.audioDevice.empty())
        audio = std::make_unique<AudioTrack>(recording, video);
    const auto slash = recording.path.rfind('/');
    auto parent = slash == std::string::npos ? "." : recording.path.substr(0, slash + 1);
    directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) return fail("open directory", AVERROR(errno));
    if (manageStorage(StorageCheck::Numbering) && (recording.eventMode || begin())) return true;
    close();
    return false;
}

bool Mp4Writer::begin()
{
    frames = 0;
    // 分段模式跳过此前正常结束或中断的同名文件。单文件模式拒绝覆盖。
    const bool numbered = recording.segmentSeconds || recording.eventMode;
    for (;;) {
        path = recording.path;
        if (numbered) {
            if (index == INT64_MAX) return fail("segment number", AVERROR(EOVERFLOW));
            char suffix[40];
            std::snprintf(suffix, sizeof suffix, "-%06lld.mp4", (long long)++index);
            path.replace(path.size() - 4, 4, suffix);
        }
        partial = path + ".part";
        if (::access(path.c_str(), F_OK) == 0) {
            if (numbered) continue;
            return fail("already exists", AVERROR(EEXIST));
        }
        if (errno != ENOENT) return fail("check path", AVERROR(errno));
        if (recording.minFreeMiB && !manageStorage(StorageCheck::FreeSpace)) return false;
        fd = ::open(partial.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) break;
        if (errno != EEXIST || !numbered) return fail("create", AVERROR(errno));
    }

    if (!markSegment()) return false;
    int rc = avformat_alloc_output_context2(&mux, nullptr, "mp4", nullptr);
    if (rc < 0) return fail("allocate muxer", rc);
    constexpr int capacity = 65536;
    auto buffer = static_cast<uint8_t*>(av_malloc(capacity));
    if (!buffer) return fail("buffer", AVERROR(ENOMEM));
    mux->pb = avio_alloc_context(buffer, capacity, 1, &fd, nullptr, writeBytes, nullptr);
    if (!mux->pb) {
        av_free(buffer);
        return fail("IO", AVERROR(ENOMEM));
    }
    mux->flags |= AVFMT_FLAG_CUSTOM_IO;
    auto stream = avformat_new_stream(mux, nullptr);
    if (!stream) return fail("stream", AVERROR(ENOMEM));
    stream->time_base = {1, audio ? 1000000 : video.fps};
    stream->avg_frame_rate = {video.fps, 1};
    auto p = stream->codecpar;
    p->codec_type = AVMEDIA_TYPE_VIDEO;
    p->codec_id = AV_CODEC_ID_H264;
    p->width = video.width;
    p->height = video.height;
    p->extradata = static_cast<uint8_t*>(av_mallocz(header.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!p->extradata) return fail("SPS/PPS", AVERROR(ENOMEM));
    std::memcpy(p->extradata, header.data(), header.size());
    p->extradata_size = int(header.size());
    if (audio) {
        rc = audio->begin(mux);
        if (rc < 0) return fail("AAC setup", rc);
    }

    rc = av_opt_set(mux->priv_data, "movflags", "empty_moov+frag_keyframe+default_base_moof", 0);
    if (rc < 0) return fail("fragment options", rc);
    rc = avformat_write_header(mux, nullptr);
    if (rc < 0) return fail("header", rc);
    if (!checkpoint()) return false;
    if (fsync(directory)) return fail("sync directory", AVERROR(errno));
    std::fprintf(stderr, "Recording to %s\n", partial.c_str());
    return true;
}

bool Mp4Writer::checkpoint()
{
    avio_flush(mux->pb);
    if (mux->pb->error < 0) return fail("write", mux->pb->error);
    if (fdatasync(fd)) return fail("sync data", AVERROR(errno));
    return true;
}

// 按完整 GOP 淘汰，确保回放从 IDR 开始。容量不足时丢弃超大的 GOP。
void Mp4Writer::remember(const std::vector<uint8_t>& bytes, bool key, int64_t capturedUs)
{
    if (!recording.preSeconds) return;
    if (key) history.emplace_back();
    if (history.empty()) return;
    history.back().push_back({bytes, capturedUs});
    cachedBytes += bytes.size();
    ++cachedFrames;
    const auto limit = int64_t(recording.preSeconds) * video.fps;
    while (!history.empty() &&
           (cachedBytes > int64_t(recording.preBufferMiB) * 1048576 ||
            cachedFrames - int64_t(history.front().size()) >= limit)) {
        for (const auto& packet : history.front()) cachedBytes -= packet.bytes.size();
        cachedFrames -= history.front().size();
        history.pop_front();
    }
}

bool Mp4Writer::write(const std::vector<uint8_t>& bytes)
{
    return writeAt(bytes, 0);
}

bool Mp4Writer::writeAt(const std::vector<uint8_t>& bytes, int64_t capturedUs)
{
    if (failed || directory < 0) return false;
    if (audio && !audio->healthy()) return fail("ALSA capture", AVERROR(EIO));
    if (!capturedUs) capturedUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (bytes.empty()) return true;
    if (bytes.size() > INT_MAX) return fail("packet size", AVERROR(EINVAL));
    const bool key = idr(bytes);
    if (!recording.eventMode) return append(bytes, key, capturedUs);
    const bool active = eventActive->load(std::memory_order_relaxed);
    if (active) remaining = int64_t(recording.postSeconds) * video.fps;
    if (!active && !remaining) {
        if (mux && !finish()) return false;
        remember(bytes, key, capturedUs);
        return true;
    }
    if (!active) --remaining;
    if (!mux) {
        if (history.empty() && !key) return true;
        if (!begin()) return false;
        for (const auto& gop : history)
            for (const auto& packet : gop)
                if (!append(packet.bytes, &packet == &gop.front(), packet.capturedUs)) return false;
        history.clear();
        cachedFrames = cachedBytes = 0;
    }
    if (!append(bytes, key, capturedUs)) return false;
    return active || remaining || finish();
}

bool Mp4Writer::append(const std::vector<uint8_t>& bytes, bool key, int64_t capturedUs)
{
    if (!frames && !key) return fail("expected first IDR", AVERROR_INVALIDDATA);
    if (key && recording.segmentSeconds && frames >= int64_t(recording.segmentSeconds) * video.fps) {
        if (!finish() || !begin()) return false;
    } else if (key && frames && recording.minFreeMiB &&
               !manageStorage(StorageCheck::FreeSpace)) return false;
    AVPacket packet{};
    packet.data = const_cast<uint8_t*>(bytes.data());
    packet.size = int(bytes.size());
    packet.pts = packet.dts = frames;
    packet.duration = 1;
    if (key) packet.flags = AV_PKT_FLAG_KEY;
    if (audio) {
        if (!frames) originUs = capturedUs;
        elapsedUs = frames ? std::max<int64_t>(elapsedUs + 1, capturedUs - originUs) : 0;
        packet.pts = packet.dts = elapsedUs;
        packet.duration = 1000000 / video.fps;
        av_packet_rescale_ts(&packet, {1, 1000000}, mux->streams[0]->time_base);
        int status = audio->advance(originUs, elapsedUs, false);
        if (status < 0) return fail("AAC write", status);
    } else {
        av_packet_rescale_ts(&packet, {1, video.fps}, mux->streams[0]->time_base);
    }
    int rc = av_write_frame(mux, &packet);
    if (rc < 0) return fail("packet", rc);
    ++frames;
    // frag_keyframe 在下一 IDR 到来时输出上一个 GOP。
    return !key || frames == 1 || checkpoint();
}

bool Mp4Writer::finish() noexcept
{
    if (mux) {
        if (!failed && frames && audio) {
            int rc = audio->advance(originUs, elapsedUs + 1000000 / video.fps, true);
            if (rc < 0) fail("AAC flush", rc);
        }
        if (!failed && frames) {
            int rc = av_write_trailer(mux);
            if (rc < 0) fail("trailer", rc);
            else checkpoint();
        }
        if (mux->pb) {
            av_freep(&mux->pb->buffer);
            avio_context_free(&mux->pb);
        }
        avformat_free_context(mux);
        mux = nullptr;
    }
    if (fd >= 0) {
        if (::close(fd)) fail("close", AVERROR(errno));
        fd = -1;
        if (!failed) {
            if (!frames) fail("no frames", AVERROR_INVALIDDATA);
            else if (renameat2(AT_FDCWD, partial.c_str(), AT_FDCWD, path.c_str(), RENAME_NOREPLACE))
                fail("publish", AVERROR(errno));
            else if (fsync(directory)) fail("sync directory", AVERROR(errno));
            else if (recording.maxSegments) manageStorage(StorageCheck::Retention);
        }
    }
    return !failed;
}

bool Mp4Writer::close() noexcept
{
    finish();
    audio.reset();
    if (directory >= 0) {
        if (::close(directory)) fail("close directory", AVERROR(errno));
        directory = -1;
    }
    return !failed;
}
