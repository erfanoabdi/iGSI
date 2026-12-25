// SPDX-License-Identifier: GPL-3.0-or-later
// Host stand-in for the NDK's media headers: a decoder that takes `delayMs` a picture, works on
// one at a time, keeps `holds` pictures until it has more input, and fills each picture's luma
// with the sample's last byte.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <vector>

struct AMediaFormat {
    std::map<std::string, int32_t> numbers;
};
struct AMediaCodecInfo {};
struct AMediaCodecBufferInfo {
    int32_t offset, size;
    int64_t presentationTimeUs;
    uint32_t flags;
};
using media_status_t = int;
constexpr media_status_t AMEDIA_OK = 0;
constexpr int AMediaCodecType_HARDWARE_ACCELERATED = 2;
constexpr uint32_t AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM = 4, AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG = 2;
constexpr int AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED = -3, AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED = -2,
              AMEDIACODEC_INFO_TRY_AGAIN_LATER = -1;
#define AMEDIAFORMAT_KEY_MIME "mime"
#define AMEDIAFORMAT_KEY_WIDTH "width"
#define AMEDIAFORMAT_KEY_HEIGHT "height"
#define AMEDIAFORMAT_KEY_COLOR_FORMAT "color-format"
#define AMEDIAFORMAT_KEY_PROFILE "profile"
#define AMEDIAFORMAT_KEY_STRIDE "stride"

namespace fake {
inline int delayMs = 5, holds = 0;
}

struct AMediaCodec {
    struct Frame {
        int64_t pts;
        uint8_t fill;
        bool eos;
        std::chrono::steady_clock::time_point ready;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Frame> frames;
    std::vector<uint8_t> input = std::vector<uint8_t>(65536), picture;
    AMediaFormat format;
    std::chrono::steady_clock::time_point busy{};
    bool eos = false;
};

inline AMediaFormat* AMediaFormat_new() { return new AMediaFormat; }
inline void AMediaFormat_delete(AMediaFormat* f) { delete f; }
inline void AMediaFormat_setString(AMediaFormat*, const char*, const char*) {}
inline void AMediaFormat_setInt32(AMediaFormat* f, const char* k, int32_t v) { f->numbers[k] = v; }
inline void AMediaFormat_setBuffer(AMediaFormat*, const char*, const void*, size_t) {}
inline bool AMediaFormat_getInt32(AMediaFormat* f, const char* k, int32_t* v) {
    auto i = f->numbers.find(k);
    if (i == f->numbers.end()) return false;
    *v = i->second;
    return true;
}
inline bool AMediaFormat_getRect(AMediaFormat*, const char*, int32_t*, int32_t*, int32_t*, int32_t*) {
    return false;
}
inline bool AMediaFormat_getBuffer(AMediaFormat*, const char*, void**, size_t*) { return false; }

inline media_status_t AMediaCodecStore_findNextDecoderForFormat(const AMediaFormat*,
                                                                const AMediaCodecInfo** info) {
    static const AMediaCodecInfo one;
    *info = *info ? nullptr : &one;
    return AMEDIA_OK;
}
inline int AMediaCodecInfo_getMediaCodecInfoType(const AMediaCodecInfo*) {
    return AMediaCodecType_HARDWARE_ACCELERATED;
}
inline int AMediaCodecInfo_isFeatureRequired(const AMediaCodecInfo*, const char*) { return 0; }
inline int AMediaCodecInfo_isFeatureSupported(const AMediaCodecInfo*, const char*) { return 0; }
inline const char* AMediaCodecInfo_getCanonicalName(const AMediaCodecInfo*) { return "fake"; }

inline AMediaCodec* AMediaCodec_createCodecByName(const char*) { return new AMediaCodec; }
inline void AMediaCodec_delete(AMediaCodec* c) { delete c; }
inline media_status_t AMediaCodec_configure(AMediaCodec* c, AMediaFormat* f, void*, void*, uint32_t) {
    c->format = *f;
    c->format.numbers[AMEDIAFORMAT_KEY_COLOR_FORMAT] = 21;
    return AMEDIA_OK;
}
inline media_status_t AMediaCodec_start(AMediaCodec*) { return AMEDIA_OK; }
inline media_status_t AMediaCodec_stop(AMediaCodec*) { return AMEDIA_OK; }
inline ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec*, int64_t) { return 0; }
inline uint8_t* AMediaCodec_getInputBuffer(AMediaCodec* c, size_t, size_t* n) {
    *n = c->input.size();
    return c->input.data();
}
inline media_status_t AMediaCodec_queueInputBuffer(AMediaCodec* c, size_t, long, size_t size,
                                                   uint64_t pts, uint32_t flags) {
    std::lock_guard lock(c->mutex);
    bool eos = flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
    auto now = std::chrono::steady_clock::now();
    c->busy = (c->busy > now ? c->busy : now) + std::chrono::milliseconds(eos ? 0 : fake::delayMs);
    c->eos = c->eos || eos;
    c->frames.push_back({int64_t(pts), size ? c->input[size - 1] : uint8_t(0), eos, c->busy});
    c->changed.notify_all();
    return AMEDIA_OK;
}
inline ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec* c, AMediaCodecBufferInfo* info,
                                               int64_t waitUs) {
    std::unique_lock lock(c->mutex);
    auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(waitUs);
    for (;;) {
        bool can = !c->frames.empty() && (c->eos || c->frames.size() > size_t(fake::holds));
        auto now = std::chrono::steady_clock::now();
        if (can && c->frames.front().ready <= now) break;
        if (now >= until) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
        c->changed.wait_until(lock, can && c->frames.front().ready < until ? c->frames.front().ready
                                                                           : until);
    }
    auto frame = c->frames.front();
    c->frames.pop_front();
    int w = c->format.numbers[AMEDIAFORMAT_KEY_WIDTH], h = c->format.numbers[AMEDIAFORMAT_KEY_HEIGHT];
    c->picture.assign(w * h * 3 / 2, frame.fill);
    *info = {0, frame.eos ? 0 : int32_t(c->picture.size()), frame.pts,
             frame.eos ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0};
    return 0;
}
inline AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec* c) { return new AMediaFormat(c->format); }
inline uint8_t* AMediaCodec_getOutputBuffer(AMediaCodec* c, size_t, size_t* n) {
    *n = c->picture.size();
    return c->picture.data();
}
inline AMediaFormat* AMediaCodec_getBufferFormat(AMediaCodec* c, size_t) {
    return new AMediaFormat(c->format);
}
inline void AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, bool) {}
