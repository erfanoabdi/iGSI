// SPDX-License-Identifier: GPL-3.0-or-later
// iOS's VideoToolbox sessions, which ikernel connects to avc.sock: an AVC or HEVC access unit
// in, the pictures out as NV12 or P010. Ported from iDroid's VideoDecoderLink.java
// (GPL-3.0, https://github.com/tiann/idroid), without what only macOS uses (Aerial,
// VP9, AV1). The pictures go straight into the guest's surfaces where it says so (surface.h).

#include <poll.h>

#include <cstdint>
#include <set>

#include <media/hardware/VideoAPI.h>  // wants <cstdint> before it

#include "codec.h"
#include "io.h"
#include "protocol.h"
#include "sps.h"
#include "surface.h"

namespace igsi::codecs {
namespace {

constexpr int kPauseMs = 5 * 60 * 1000;
constexpr size_t kMaxPending = 64;

// HEVC Main and Main 10 (MediaCodecInfo.CodecProfileLevel).
constexpr int32_t kHevcMain = 1, kHevcMain10 = 2;

Format outputFormat(const char* mime, int width, int height, bool tenBit, int32_t color) {
    Format format = videoFormat(mime, width, height);
    AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_COLOR_FORMAT, color);
    if (mime == kMimeHevc)
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_PROFILE,
                              tenBit ? kHevcMain10 : kHevcMain);
    return format;
}

bool supports(const char* mime, bool tenBit) {
    Format format = outputFormat(mime, 0, 0, tenBit, tenBit ? kColorP010 : kColorFlexible);
    return forHardware(format.get(), [](const AMediaCodecInfo*) { return true; });
}

// Once: the list does not change while the phone runs. HEVC only with both Main and Main 10,
// as the guest's factory chooses before it has seen the stream.
uint8_t capabilities() {
    static const uint8_t mask = [] {
        uint8_t m = kAdmitted;
        if (supports(kMimeAvc, false)) m |= kAvc;
        if (supports(kMimeHevc, false) && supports(kMimeHevc, true)) m |= kHevc;
        LOGI("hardware decoders:%s%s", m & kAvc ? " AVC" : "", m & kHevc ? " HEVC" : "");
        return m;
    }();
    return mask;
}

class Session {
  public:
    explicit Session(int fd) : fd_(fd) {}
    ~Session() {
        if (codec_) AMediaCodec_stop(codec_.get());
    }
    bool run();  // whether the stream was drained, which the guest waits to be told

  private:
    bool header();
    bool parameter(int type, Bytes* csd, Bytes* nal);
    bool start();
    int readSample();  // -1: the session is over
    bool submit(int size);
    int receive(int64_t waitUs);  // 1: something came, 0: nothing yet, -1: failed
    bool send(int32_t tag, const uint8_t* data, size_t size, const AMediaFormat* format);

    const int fd_;
    bool surfaces_ = false;  // the guest takes pictures straight into its surfaces
    Surfaces surface_;
    bool hevc_ = false, tenBit_ = false, outputEos_ = false, fullRange_ = false;
    int width_ = 0, height_ = 0;
    Bytes csd0_, csd1_, sample_, picture_;
    std::set<int64_t> pending_;
    size_t held_ = 0;  // pictures the codec keeps back until it gets more input
    int64_t probe_ = 32;  // the request that next checks whether it still does
    int64_t submitted_ = 0, delivered_ = 0, direct_ = 0;
    Codec codec_;
};

// A parameter set as the guest sends it (no start code), appended to csd with one.
bool Session::parameter(int type, Bytes* csd, Bytes* nal) {
    int32_t length;
    if (!readInt(fd_, &length) || length < 2 || length > 65535) return false;
    Bytes bytes(length);
    if (!readAll(fd_, bytes.data(), bytes.size())) return false;
    if (hevc_ ? (length < 3 || bytes[0] != type * 2 || bytes[1] != 1) : (bytes[0] & 0x9f) != type)
        return false;
    csd->insert(csd->end(), {0, 0, 0, 1});
    csd->insert(csd->end(), bytes.begin(), bytes.end());
    if (nal) *nal = std::move(bytes);
    return true;
}

bool Session::header() {
    int32_t magic, width, height;
    if (!readInt(fd_, &magic)) return false;
    // The top bit: the guest takes pictures straight into its surfaces (surface.h).
    surfaces_ = magic < 0;
    magic &= 0x7fffffff;
    if (magic != int32_t(kMagicAvc) && magic != int32_t(kMagicHevc)) {
        LOGW("unsupported video request %08x", magic);
        return false;
    }
    hevc_ = magic == int32_t(kMagicHevc);
    if (!readInt(fd_, &width) || !readInt(fd_, &height) || !validSize(width, height)) return false;
    width_ = width;
    height_ = height;
    if (!hevc_) {
        if (!parameter(7, &csd0_, nullptr) || !parameter(8, &csd1_, nullptr)) return false;
    } else {
        Bytes sps;
        if (!parameter(32, &csd0_, nullptr) || !parameter(33, &csd0_, &sps) ||
            !parameter(34, &csd0_, nullptr) ||
            !hevcDepth(sps.data(), sps.size(), width_, height_, &tenBit_))
            return false;
    }
    decodeOrder(csd0_, hevc_);
    return true;
}

bool Session::start() {
    const char* mime = hevc_ ? kMimeHevc : kMimeAvc;
    // AVC can crop its last macroblock row: try the coded height if the picture's is refused.
    for (int height : {height_, (height_ + 15) & ~15}) {
        if (hevc_ && height != height_) break;
        // Semiplanar first, so that a row is copied at once; then whatever the codec likes.
        for (int32_t color : {tenBit_ ? kColorP010 : kColorNv12, kColorFlexible}) {
            if (tenBit_ && color == kColorFlexible) break;
            Format format = outputFormat(mime, width_, height, tenBit_, color);
            AMediaFormat_setBuffer(format.get(), "csd-0", csd0_.data(), csd0_.size());
            if (!hevc_) AMediaFormat_setBuffer(format.get(), "csd-1", csd1_.data(), csd1_.size());
            bool ok = forHardware(format.get(), [&](const AMediaCodecInfo* info) {
                Codec codec(AMediaCodec_createCodecByName(AMediaCodecInfo_getCanonicalName(info)));
                if (!codec) return false;
                AMediaFormat_setInt32(format.get(), "low-latency",
                                      AMediaCodecInfo_isFeatureSupported(info, "low-latency") > 0);
                // Each request waits for its picture: decode at full clocks, not at the pace of
                // the frame rate.
                AMediaFormat_setInt32(format.get(), "priority", 0);
                AMediaFormat_setInt32(format.get(), "operating-rate", INT16_MAX);
                LOGI("low latency %d", AMediaCodecInfo_isFeatureSupported(info, "low-latency"));
                if (AMediaCodec_configure(codec.get(), format.get(), nullptr, nullptr, 0) != AMEDIA_OK ||
                    AMediaCodec_start(codec.get()) != AMEDIA_OK)
                    return false;
                LOGI("%s %s %dx%d", AMediaCodecInfo_getCanonicalName(info),
                     tenBit_ ? "10-bit" : "8-bit", width_, height_);
                codec_ = std::move(codec);
                return true;
            });
            if (ok) return true;
        }
    }
    LOGW("no hardware decoder for %s %dx%d", mime, width_, height_);
    return false;
}

// The guest's request: a length, then the next tag and the access unit, or 0 to drain.
int Session::readSample() {
    int32_t size, tag;
    if (!readInt(fd_, &size)) return -1;
    if (size == 0) return 0;
    if (size < 4 || size_t(size) > kMaxSample || !readInt(fd_, &tag) ||
        uint32_t(tag) != uint64_t(submitted_) + 1)
        return -1;
    sample_.resize(size);
    if (!readAll(fd_, sample_.data(), size) || !annexB(sample_.data(), size, hevc_)) return -1;
    decodeOrder(sample_, hevc_);  // a stream may repeat its parameter sets
    return int(hevc_ ? sample_.size() : stripTrailingNonVcl(sample_.data(), sample_.size()));
}

bool Session::submit(int size) {
    int64_t deadline = nowMs() + 2000;
    ssize_t index;
    while ((index = AMediaCodec_dequeueInputBuffer(codec_.get(), 2000)) < 0) {
        // The decoder may need an output buffer back before it takes input.
        if (receive(0) < 0 || outputEos_ || nowMs() >= deadline) return false;
    }
    bool eos = size == 0;
    size_t capacity = 0;
    uint8_t* input = AMediaCodec_getInputBuffer(codec_.get(), index, &capacity);
    int64_t pts = 0;
    if (!eos) {
        if (!input || size_t(size) > capacity || pending_.size() >= kMaxPending) return false;
        memcpy(input, sample_.data(), size);
        pts = ++submitted_ * 1000;
        pending_.insert(pts);
    }
    if (AMediaCodec_queueInputBuffer(codec_.get(), index, 0, size, pts,
                                     eos ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0) != AMEDIA_OK)
        return false;
    // A player may send nothing more until it has this picture (Safari's media source does), and
    // the pictures only travel while a request is open: wait for every one. The stream was told to
    // have no reordering (sps.h); what a codec keeps back anyway, a wait that ran out tells, and
    // later requests do not wait for that many until one checks again. A drain takes all there is.
    if (held_ && submitted_ >= probe_) {
        held_ = 0;
        probe_ = submitted_ * 2;
    }
    deadline = nowMs() + (eos ? 3000 : 500);
    while (!outputEos_) {
        bool due = pending_.size() > held_;
        int64_t left = deadline - nowMs();
        if (left <= 0) break;
        int got = receive(eos ? 10000 : due ? left * 1000 : 0);
        if (got < 0) return false;
        if (!got && !eos && !due) break;
    }
    if (!eos) held_ = pending_.size();
    return outputEos_ == eos && !(outputEos_ && !pending_.empty());
}

int Session::receive(int64_t waitUs) {
    AMediaCodecBufferInfo info;
    ssize_t index = AMediaCodec_dequeueOutputBuffer(codec_.get(), &info, waitUs);
    if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
        Format format(AMediaCodec_getOutputFormat(codec_.get()));
        int32_t range = 0;
        fullRange_ = AMediaFormat_getInt32(format.get(), "color-range", &range) && range == 1;
        return 1;
    }
    if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) return 1;
    if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return 0;
    if (index < 0) return -1;
    outputEos_ = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
    bool ok = true;
    if (info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) {
        // B frames change the order: the time says which request's picture this is.
        ok = pending_.erase(info.presentationTimeUs) == 1;
        size_t capacity = 0;
        const uint8_t* data = AMediaCodec_getOutputBuffer(codec_.get(), index, &capacity);
        Format format(AMediaCodec_getBufferFormat(codec_.get(), index));
        ok = ok && data && format &&
             send(int32_t(info.presentationTimeUs / 1000), data + info.offset, info.size,
                  format.get());
    }
    AMediaCodec_releaseOutputBuffer(codec_.get(), index, false);
    return ok ? 1 : -1;
}

bool Session::send(int32_t tag, const uint8_t* data, size_t size, const AMediaFormat* format) {
    AMediaFormat* f = const_cast<AMediaFormat*>(format);
    int bytes = tenBit_ ? 2 : 1;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    if (!AMediaFormat_getRect(f, "crop", &left, &top, &right, &bottom)) {
        right = width_ - 1;
        bottom = height_ - 1;
    }
    if (right - left + 1 != width_ || bottom - top + 1 != height_ || ((left | top) & 1)) {
        LOGW("unsupported crop %d,%d %d,%d for %dx%d", left, top, right, bottom, width_, height_);
        return false;
    }
    Plane planes[3];
    void* blob = nullptr;
    size_t blobSize = 0;
    android::MediaImage2 image;
    if (AMediaFormat_getBuffer(f, "image-data", &blob, &blobSize) && blobSize >= sizeof(image)) {
        memcpy(&image, blob, sizeof(image));
        if (image.mType != android::MediaImage2::MEDIA_IMAGE_TYPE_YUV || image.mNumPlanes != 3 ||
            image.mBitDepthAllocated != uint32_t(8 * bytes)) {
            LOGW("unexpected picture: type %u, %u bits", unsigned(image.mType),
                 unsigned(image.mBitDepthAllocated));
            return false;
        }
        for (int p = 0; p < 3; p++)
            planes[p] = {image.mPlane[p].mOffset, image.mPlane[p].mColInc, image.mPlane[p].mRowInc};
    } else {
        int32_t color = 0, stride = 0, slice = 0;
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &color);
        if (color != (tenBit_ ? kColorP010 : kColorNv12)) {
            LOGW("no layout for picture format %d", color);
            return false;
        }
        if (!AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_STRIDE, &stride)) stride = width_ * bytes;
        if (!AMediaFormat_getInt32(f, "slice-height", &slice) || slice <= 0) slice = height_;
        size_t chroma = size_t(stride) * slice;
        planes[0] = {0, bytes, stride};
        planes[1] = {chroma, 2 * bytes, stride};
        planes[2] = {chroma + bytes, 2 * bytes, stride};
    }
    size_t row = size_t(width_) * bytes;
    size_t luma = row * height_;
    bool packed = false;
    auto pack = [&](uint8_t* y, uint8_t* uv, size_t stride) {
        packed = packPlanes(data, size, planes, left, top, width_, height_, bytes, y, uv, stride);
        if (packed && fullRange_) {
            size_t plane = stride * height_;
            toVideoRange(y, plane, plane, tenBit_);
            toVideoRange(uv, 0, plane / 2, tenBit_);
        }
    };
    if (!writeInt(fd_, tag)) return false;
    Surfaces::Result result = Surfaces::Result::Socket;
    if (surfaces_) result = surface_.deliver(fd_, row, height_, pack);
    if (result == Surfaces::Result::Failed) return false;
    if (result == Surfaces::Result::Socket) {
        picture_.resize(luma * 3 / 2);
        pack(picture_.data(), picture_.data() + luma, row);
    }
    if (result != Surfaces::Result::Discarded && !packed) {
        LOGW("picture does not fit its buffer");
        return false;
    }
    if (result == Surfaces::Result::Socket && !writeAll(fd_, picture_.data(), picture_.size()))
        return false;
    if (result == Surfaces::Result::Written) {
        if (!writeInt(fd_, 1)) return false;
        direct_++;
    }
    delivered_++;
    return true;
}

bool Session::run() {
    if (!header() || !start() || !writeInt(fd_, tenBit_ ? 10 : 0)) return false;
    bool drained = false;
    while (!drained) {
        // A paused player waits between requests; half a request still times out.
        pollfd input{fd_, POLLIN, 0};
        if (poll(&input, 1, kPauseMs) <= 0) break;
        int size = readSample();
        if (size < 0) break;  // also a seek: the guest drops the session
        if (!submit(size)) {
            LOGW("decoder stopped after %lld pictures", static_cast<long long>(delivered_));
            break;
        }
        drained = size == 0;
        if (!drained && !writeInt(fd_, 0)) break;  // no more pictures in this reply
    }
    LOGI("decoder: %lld pictures of %lld, %lld into the guest's surfaces",
         static_cast<long long>(delivered_), static_cast<long long>(submitted_),
         static_cast<long long>(direct_));
    return drained;
}

}  // namespace

void findDecoders() {
    capabilities();
}

bool serveDecoder(int fd) {
    timeouts(fd, 5, 5);
    int size = 4 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    uint8_t mask = capabilities();
    // The answer takes the guest's decoder factory over; with no codec it keeps its own.
    if (!writeAll(fd, &mask, 1) || mask == kAdmitted) return false;
    return Session(fd).run();
}

}  // namespace igsi::codecs
