// SPDX-License-Identifier: GPL-3.0-or-later
// iOS's encoders, on ikernel's modes 8 (AVC: camera recordings, airplayd's screen) and 9 (HEVC:
// avconferenced's AirPlay mirroring): one NV12 frame in, one access unit out. Ported from
// iDroid's VideoEncoderLink.java (GPL-3.0, https://github.com/tiann/idroid).

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "codec.h"
#include "io.h"
#include "protocol.h"

namespace igsi::codecs {
namespace {

Format inputFormat(const char* mime, int width, int height) {
    Format format = videoFormat(mime, width, height);
    AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_COLOR_FORMAT, kColorNv12);
    return format;
}

bool hasHardware(const char* mime) {
    Format format = inputFormat(mime, 0, 0);
    return forHardware(true, format.get(), [](const AMediaCodecInfo*) { return true; });
}

class Encoder {
  public:
    Encoder(int fd, bool screen) : fd_(fd), screen_(screen) {}
    ~Encoder() {
        if (codec_) AMediaCodec_stop(codec_.get());
    }
    void run();

  private:
    bool open();
    bool submit(int64_t pts);
    bool receive(int64_t pts);
    void drain();

    const int fd_;
    const bool screen_;
    int width_ = 0, height_ = 0, rate_ = 30, bits_ = 0;
    int minBits_ = 0, maxBits_ = 0;
    int stride_ = 0, slice_ = 0;
    Codec codec_;
    Bytes pixels_, encoded_, csd_;
    bool key_ = false;

    std::mutex lock_;
    std::condition_variable changed_;
    int queued_ = 0;
    bool stop_ = false;
};

bool Encoder::open() {
    const char* mime = screen_ ? kMimeHevc : kMimeAvc;
    // First an encoder that takes the rate asked for, then one with the rate brought into range.
    for (bool clamp : {false, true}) {
        Format probe = inputFormat(mime, width_, height_);
        bool ok = forHardware(true, probe.get(), [&](const AMediaCodecInfo* info) {
            const ACodecVideoCapabilities* video = nullptr;
            AIntRange range{0, 0};
            if (AMediaCodecInfo_getVideoCapabilities(info, &video) == AMEDIA_OK && video)
                ACodecVideoCapabilities_getBitrateRange(video, &range);
            int bits = clampBitrate(bits_, range.mLower, range.mUpper);
            if (clamp == (bits == bits_)) return false;
            Format format = inputFormat(mime, width_, height_);
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_FRAME_RATE, rate_);
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_BIT_RATE, bits);
            // iOS asks for the key frames of its stream itself, when the receiver lost one.
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, screen_ ? -1 : 1);
            AMediaFormat_setInt32(format.get(), "max-bframes", 0);
            AMediaFormat_setInt32(format.get(), "latency", 0);
            AMediaFormat_setInt32(format.get(), "priority", 0);
            AMediaFormat_setInt32(format.get(), "color-standard", screen_ ? 1 : 4);  // BT.709, 601
            AMediaFormat_setInt32(format.get(), "color-range", 2);     // limited
            AMediaFormat_setInt32(format.get(), "color-transfer", 3);  // SDR
            // The screen goes out as it is encoded: movement is not to burst past the rate.
            const ACodecEncoderCapabilities* encoder = nullptr;
            if (screen_ && AMediaCodecInfo_getEncoderCapabilities(info, &encoder) == AMEDIA_OK &&
                encoder && ACodecEncoderCapabilities_isBitrateModeSupported(encoder, ABITRATE_MODE_CBR))
                AMediaFormat_setInt32(format.get(), "bitrate-mode", ABITRATE_MODE_CBR);
            Codec codec(AMediaCodec_createCodecByName(AMediaCodecInfo_getCanonicalName(info)));
            if (!codec ||
                AMediaCodec_configure(codec.get(), format.get(), nullptr, nullptr,
                                      AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK ||
                AMediaCodec_start(codec.get()) != AMEDIA_OK)
                return false;
            LOGI("%s %dx%d %d fps %d bit/s", AMediaCodecInfo_getCanonicalName(info), width_,
                 height_, rate_, bits);
            codec_ = std::move(codec);
            minBits_ = range.mLower;
            maxBits_ = range.mUpper;
            return true;
        });
        if (ok) break;
    }
    if (!codec_) {
        LOGW("no hardware %s encoder for %dx%d", mime, width_, height_);
        return false;
    }
    Format layout(AMediaCodec_getInputFormat(codec_.get()));
    if (!AMediaFormat_getInt32(layout.get(), AMEDIAFORMAT_KEY_STRIDE, &stride_)) stride_ = width_;
    if (!AMediaFormat_getInt32(layout.get(), "slice-height", &slice_) || slice_ == 0)
        slice_ = height_;
    return stride_ >= width_ && slice_ >= height_;
}

bool Encoder::submit(int64_t pts) {
    ssize_t index = AMediaCodec_dequeueInputBuffer(codec_.get(), 500000);
    if (index < 0) return false;
    size_t capacity = 0;
    uint8_t* buffer = AMediaCodec_getInputBuffer(codec_.get(), index, &capacity);
    // The last row of chroma ends with the picture, not with the stride.
    size_t used = size_t(stride_) * (slice_ + height_ / 2 - 1) + width_;
    if (!buffer || used > capacity) return false;
    for (int y = 0; y < height_ * 3 / 2; y++)
        memcpy(buffer + size_t(y < height_ ? y : slice_ + y - height_) * stride_,
               pixels_.data() + size_t(y) * width_, width_);
    return AMediaCodec_queueInputBuffer(codec_.get(), index, 0, used, pts, 0) == AMEDIA_OK;
}

// The access unit of the frame at pts, into encoded_. One frame in, one out: no look-ahead.
bool Encoder::receive(int64_t pts) {
    for (;;) {
        AMediaCodecBufferInfo info;
        ssize_t index = AMediaCodec_dequeueOutputBuffer(codec_.get(), &info, 500000);
        if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return false;
        if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED ||
            index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)
            continue;
        if (index < 0) return false;
        size_t capacity = 0;
        const uint8_t* data = AMediaCodec_getOutputBuffer(codec_.get(), index, &capacity);
        bool config = info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG;
        bool ok = data && info.size > 0 && (config || info.presentationTimeUs == pts);
        if (ok) {
            Bytes& to = config ? csd_ : encoded_;
            to.assign(data + info.offset, data + info.offset + info.size);
            key_ = info.flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME;
        }
        AMediaCodec_releaseOutputBuffer(codec_.get(), index, false);
        if (!ok) return false;
        if (!config) return true;
    }
}

// Writes each frame's access unit while the next one is read.
void Encoder::drain() {
    int frames = 0;
    for (;;) {
        {
            std::unique_lock lock(lock_);
            changed_.wait(lock, [&] { return stop_ || queued_ > 0; });
            if (stop_) break;
            queued_--;
        }
        frames++;
        if (!receive(frames * 1000000LL / rate_) || (frames == 1 && !key_) ||
            !writeInt(fd_, key_ ? int32_t(encoded_.size()) : -int32_t(encoded_.size())) ||
            !writeAll(fd_, encoded_.data(), encoded_.size())) {
            LOGW("encoder output failed at frame %d", frames);
            shutdown(fd_, SHUT_RD);  // ends the reader
            break;
        }
    }
    LOGI("encoded %d frames", frames);
}

void Encoder::run() {
    if (screen_) {
        // iOS opens its encoder before it has settled the rates, and sends them with the first
        // frame, if that session gets one. Without an encoder here it is told so at once.
        if (!hasHardware(kMimeHevc) || !writeInt(fd_, 1)) return;
        timeouts(fd_, 0, 5);
    }
    int32_t w, h, rate = 30, bits = 0;
    if (!readInt(fd_, &w) || !readInt(fd_, &h) || !validSize(w, h)) return;
    if (screen_ && (!readInt(fd_, &rate) || !readInt(fd_, &bits))) return;
    if (!screen_) bits = int32_t(std::min<int64_t>(int64_t(w) * h * 9, INT32_MAX));
    if (rate <= 0 || rate > 240 || bits <= 0) return;
    width_ = w;
    height_ = h;
    rate_ = rate;
    bits_ = bits;
    if (!open()) return;
    // Admit only a codec that returns a frame at once: a black one gives the parameter sets.
    // The guest keeps its software encoder until it has them.
    size_t luma = size_t(width_) * height_;
    pixels_.assign(luma * 3 / 2, 128);
    memset(pixels_.data(), 16, luma);
    if (!submit(0) || !receive(0)) return;
    Format output(AMediaCodec_getOutputFormat(codec_.get()));
    Bytes csd;
    for (const char* key : {"csd-0", "csd-1"}) {
        void* data = nullptr;
        size_t size = 0;
        if (AMediaFormat_getBuffer(output.get(), key, &data, &size))
            csd.insert(csd.end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    }
    std::vector<Bytes> sets = parameterSets(csd.empty() ? csd_ : csd, screen_);
    if (sets.empty()) {
        LOGW("no parameter sets from the encoder");
        return;
    }
    for (const Bytes& set : sets)
        if (!writeInt(fd_, set.size())) return;
    for (const Bytes& set : sets)
        if (!writeAll(fd_, set.data(), set.size())) return;
    timeouts(fd_, 0, 5);  // a paused recording can be idle for long

    std::thread writer([this] { drain(); });
    int64_t frames = 0;
    uint8_t request;
    while (readAll(fd_, &request, 1)) {
        int32_t rateChange = 0;  // a new bit rate, or 0 for the one it has
        if (screen_ && !readInt(fd_, &rateChange)) break;
        Format change(AMediaFormat_new());
        bool sync = frames == 0 || request != 0;
        if (sync) AMediaFormat_setInt32(change.get(), "request-sync", 0);
        if (rateChange > 0)
            AMediaFormat_setInt32(change.get(), "video-bitrate",
                                  clampBitrate(rateChange, minBits_, maxBits_));
        if (sync || rateChange > 0) AMediaCodec_setParameters(codec_.get(), change.get());
        if (!readAll(fd_, pixels_.data(), pixels_.size()) || !submit(++frames * 1000000 / rate_))
            break;
        {
            std::lock_guard lock(lock_);
            queued_++;
        }
        changed_.notify_one();
    }
    {
        // The guest waits for every reply before it closes the stream.
        std::lock_guard lock(lock_);
        stop_ = true;
    }
    changed_.notify_one();
    writer.join();
}

}  // namespace

void serveEncoder(int fd, bool screen) {
    timeouts(fd, 5, 5);
    Encoder(fd, screen).run();
}

}  // namespace igsi::codecs
