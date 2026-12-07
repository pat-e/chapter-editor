#include "keyframes.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

namespace {

struct FormatCloser {
    void operator()(AVFormatContext* ctx) const {
        if (ctx) avformat_close_input(&ctx);
    }
};
using FormatPtr = std::unique_ptr<AVFormatContext, FormatCloser>;

struct PacketFree {
    void operator()(AVPacket* pkt) const { av_packet_free(&pkt); }
};

bool openInput(const std::string& path, FormatPtr& out, int& videoStream, std::string& error) {
    AVFormatContext* raw = nullptr;
    // FFmpeg's file protocol accepts UTF-8 paths on every platform.
    if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0) {
        error = "Could not open file for keyframe indexing.";
        return false;
    }
    out.reset(raw);
    if (avformat_find_stream_info(raw, nullptr) < 0) {
        error = "Could not read stream information.";
        return false;
    }
    videoStream = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoStream < 0) {
        error = "No video stream found.";
        return false;
    }
    return true;
}

double fileDurationSec(const AVFormatContext* ctx) {
    if (ctx->duration == AV_NOPTS_VALUE || ctx->duration <= 0) return 0.0;
    return static_cast<double>(ctx->duration) / AV_TIME_BASE;
}

void sortUnique(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }),
            v.end());
}

// Reads keyframes from the demuxer index. Matroska parses its cues lazily on the first seek.
std::vector<double> keyframesFromIndex(AVFormatContext* ctx, int vs) {
    AVStream* st = ctx->streams[vs];
    av_seek_frame(ctx, vs, 0, AVSEEK_FLAG_BACKWARD);
    std::vector<double> times;
    const int count = avformat_index_get_entries_count(st);
    const double tb = av_q2d(st->time_base);
    for (int i = 0; i < count; ++i) {
        const AVIndexEntry* e = avformat_index_get_entry(st, i);
        if (e && (e->flags & AVINDEX_KEYFRAME) && e->timestamp != AV_NOPTS_VALUE) {
            times.push_back(static_cast<double>(e->timestamp) * tb);
        }
    }
    sortUnique(times);
    return times;
}

}  // namespace

KeyframeScanResult scanKeyframes(const std::string& utf8Path, const KeyframeProgressCallback& progress) {
    KeyframeScanResult result;
    av_log_set_level(AV_LOG_ERROR);

    FormatPtr ctx;
    int vs = -1;
    if (!openInput(utf8Path, ctx, vs, result.error)) {
        return result;
    }

    // Trust the index only if it spans (nearly) the whole file; partial cues would leave gaps.
    const double duration = fileDurationSec(ctx.get());
    std::vector<double> indexed = keyframesFromIndex(ctx.get(), vs);
    if (indexed.size() >= 2 && (duration <= 0.0 || indexed.back() >= duration * 0.9 - 30.0)) {
        result.times = std::move(indexed);
        result.fromIndex = true;
        return result;
    }

    // Fall back to reading every packet of the video stream (I/O bound, no decoding).
    ctx.reset();
    if (!openInput(utf8Path, ctx, vs, result.error)) {
        return result;
    }
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        if (static_cast<int>(i) != vs) ctx->streams[i]->discard = AVDISCARD_ALL;
    }
    const double tb = av_q2d(ctx->streams[vs]->time_base);
    const int64_t totalBytes = ctx->pb ? avio_size(ctx->pb) : -1;

    std::unique_ptr<AVPacket, PacketFree> pkt(av_packet_alloc());
    int lastPercent = -1;
    unsigned counter = 0;
    while (av_read_frame(ctx.get(), pkt.get()) >= 0) {
        if (pkt->stream_index == vs && (pkt->flags & AV_PKT_FLAG_KEY)) {
            const int64_t ts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
            if (ts != AV_NOPTS_VALUE) {
                result.times.push_back(static_cast<double>(ts) * tb);
            }
        }
        av_packet_unref(pkt.get());

        if (progress && (++counter % 256) == 0) {
            int percent = 0;
            if (totalBytes > 0) {
                percent = static_cast<int>(std::clamp<int64_t>(avio_tell(ctx->pb) * 100 / totalBytes, 0, 100));
            }
            if (percent != lastPercent || (counter % 4096) == 0) {
                lastPercent = percent;
                if (!progress(percent)) {
                    result.cancelled = true;
                    result.times.clear();
                    return result;
                }
            }
        }
    }
    sortUnique(result.times);
    if (result.times.empty()) {
        result.error = "No keyframes found.";
    }
    return result;
}

double nearestKeyframe(const std::vector<double>& keyframes, double t) {
    if (keyframes.empty()) return t;
    auto it = std::lower_bound(keyframes.begin(), keyframes.end(), t);
    if (it == keyframes.end()) return keyframes.back();
    if (it == keyframes.begin()) return *it;
    const double after = *it;
    const double before = *(it - 1);
    return (t - before <= after - t) ? before : after;
}
