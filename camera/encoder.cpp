// SPDX-License-Identifier: GPL-3.0-or-later
// iOS's video encoder on MediaCodec: one NV12 frame in, one access unit out, all integers
// big-endian. Derived from iDroid's VideoEncoderLink (GPL-3.0, https://github.com/tiann/idroid).
#define LOG_TAG "igsi-camera"

#include "encoder.h"

#include <arpa/inet.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaCodecInfo.h>
#include <media/NdkMediaCodecStore.h>
#include <media/NdkMediaFormat.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <log/log.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

#include "frames.h"
#include "io.h"

namespace igsi {
namespace {

constexpr int kColorNv12 = 21;  // COLOR_FormatYUV420SemiPlanar
constexpr int64_t kWaitUs = 500000;
constexpr uint32_t kKeyFrame = 1;  // BUFFER_FLAG_KEY_FRAME

bool read_int(int fd, int32_t* out) {
    uint32_t v;
    if (!read_full(fd, &v, sizeof(v))) return false;
    *out = static_cast<int32_t>(ntohl(v));
    return true;
}

bool write_int(int fd, int32_t value) {
    const uint32_t v = htonl(static_cast<uint32_t>(value));
    return write_full(fd, &v, sizeof(v));
}

std::mutex g_store;  // AMediaCodecStore fills its list at the first call, without a lock

const char* mime_type(bool screen) { return screen ? "video/hevc" : "video/avc"; }

// The phone's hardware encoders that take the format, in Android's order. g_store held. A
// software one is no use: iOS has its own, which it takes when there is none here.
std::vector<const AMediaCodecInfo*> hardware(const AMediaFormat* format) {
    std::vector<const AMediaCodecInfo*> found;
    const AMediaCodecInfo* info = nullptr;
    while (AMediaCodecStore_findNextEncoderForFormat(format, &info) == AMEDIA_OK && info != nullptr) {
        if (AMediaCodecInfo_getMediaCodecInfoType(info) == AMediaCodecType_HARDWARE_ACCELERATED) {
            found.push_back(info);
        }
    }
    return found;
}

bool has_hardware(bool screen) {
    std::lock_guard<std::mutex> lock(g_store);
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", mime_type(screen));
    const bool found = !hardware(f).empty();
    AMediaFormat_delete(f);
    return found;
}

struct Encoder {
    AMediaCodec* codec = nullptr;
    int width = 0, height = 0, stride = 0, slice = 0;
    int rate = 30;
    AIntRange bitrates{0, 0};
    std::vector<uint8_t> pixels, encoded;
    bool key = false;

    ~Encoder() { drop(); }

    void drop() {
        if (codec == nullptr) return;
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        codec = nullptr;
    }

    int clamp_bitrate(int bits) const {
        if (bitrates.mUpper <= 0 || bitrates.mLower > bitrates.mUpper) return bits;
        return std::clamp(bits, bitrates.mLower, bitrates.mUpper);
    }

    // The first encoder that starts: those that have the bitrate, then the others at the
    // nearest one they have.
    bool start(bool screen, int bits) {
        std::lock_guard<std::mutex> lock(g_store);
        AMediaFormat* f = AMediaFormat_new();
        AMediaFormat_setString(f, "mime", mime_type(screen));
        AMediaFormat_setInt32(f, "width", width);
        AMediaFormat_setInt32(f, "height", height);
        AMediaFormat_setInt32(f, "frame-rate", rate);
        const auto infos = hardware(f);
        AMediaFormat_delete(f);
        for (const bool clamped : {false, true}) {
            for (const AMediaCodecInfo* info : infos) {
                const ACodecVideoCapabilities* video = nullptr;
                bitrates = {0, 0};
                if (AMediaCodecInfo_getVideoCapabilities(info, &video) == AMEDIA_OK && video != nullptr) {
                    ACodecVideoCapabilities_getBitrateRange(video, &bitrates);
                }
                if ((clamp_bitrate(bits) != bits) != clamped) continue;
                if (start(info, screen, clamp_bitrate(bits))) return true;
                drop();
            }
        }
        ALOGW("no hardware %s encoder for %dx%d", mime_type(screen), width, height);
        return false;
    }

    bool start(const AMediaCodecInfo* info, bool screen, int bits) {
        const char* mime = mime_type(screen);
        const char* name = AMediaCodecInfo_getCanonicalName(info);
        codec = AMediaCodec_createCodecByName(name);
        if (codec == nullptr) return false;
        AMediaFormat* f = AMediaFormat_new();
        AMediaFormat_setString(f, "mime", mime);
        AMediaFormat_setInt32(f, "width", width);
        AMediaFormat_setInt32(f, "height", height);
        AMediaFormat_setInt32(f, "color-format", kColorNv12);
        AMediaFormat_setInt32(f, "frame-rate", rate);
        AMediaFormat_setInt32(f, "bitrate", bits);
        // iOS asks for the key frames of its screen stream itself.
        AMediaFormat_setInt32(f, "i-frame-interval", screen ? -1 : 1);
        AMediaFormat_setInt32(f, "max-bframes", 0);
        AMediaFormat_setInt32(f, "latency", 0);
        AMediaFormat_setInt32(f, "priority", 0);
        AMediaFormat_setInt32(f, "color-standard", screen ? 1 : 4);  // BT.709, BT.601
        AMediaFormat_setInt32(f, "color-range", 2);                  // limited
        AMediaFormat_setInt32(f, "color-transfer", 3);               // SDR video
        // The screen goes out as it is encoded: a moving picture is not to burst past the rate.
        const ACodecEncoderCapabilities* caps = nullptr;
        if (screen && AMediaCodecInfo_getEncoderCapabilities(info, &caps) == AMEDIA_OK &&
            caps != nullptr && ACodecEncoderCapabilities_isBitrateModeSupported(caps, ABITRATE_MODE_CBR) > 0) {
            AMediaFormat_setInt32(f, "bitrate-mode", ABITRATE_MODE_CBR);
        }
        media_status_t status = AMediaCodec_configure(codec, f, nullptr, nullptr,
                                                      AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
        AMediaFormat_delete(f);
        if (status != AMEDIA_OK || AMediaCodec_start(codec) != AMEDIA_OK) {
            ALOGW("%s %dx%d: %d", name, width, height, status);
            return false;
        }
        stride = width;
        slice = height;
        AMediaFormat* in = AMediaCodec_getInputFormat(codec);
        if (in != nullptr) {
            int32_t v;
            if (AMediaFormat_getInt32(in, "stride", &v) && v > 0) stride = v;
            if (AMediaFormat_getInt32(in, "slice-height", &v) && v > 0) slice = v;
            AMediaFormat_delete(in);
        }
        return stride >= width && slice >= height;
    }

    bool submit(int64_t pts) {
        const ssize_t index = AMediaCodec_dequeueInputBuffer(codec, kWaitUs);
        if (index < 0) return false;
        size_t capacity = 0;
        uint8_t* buffer = AMediaCodec_getInputBuffer(codec, index, &capacity);
        const size_t length = static_cast<size_t>(stride) * (slice + height / 2);
        if (buffer == nullptr) return false;
        size_t used = 0;
        for (int y = 0; y < height * 3 / 2; y++) {
            const size_t at = static_cast<size_t>(y < height ? y : slice + y - height) * stride;
            if (at + width > capacity) return false;
            memcpy(buffer + at, pixels.data() + static_cast<size_t>(y) * width, width);
            used = at + width;
        }
        return AMediaCodec_queueInputBuffer(codec, index, 0, std::min(length, used), pts, 0) ==
               AMEDIA_OK;
    }

    // The next access unit, which has to be the one of pts: the guest waits for each.
    bool receive(int64_t pts) {
        for (;;) {
            AMediaCodecBufferInfo info;
            const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, kWaitUs);
            if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return false;
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED ||
                index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
                continue;
            }
            if (index < 0) return false;
            if ((info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) != 0) {
                AMediaCodec_releaseOutputBuffer(codec, index, false);
                continue;
            }
            size_t capacity = 0;
            const uint8_t* data = AMediaCodec_getOutputBuffer(codec, index, &capacity);
            const bool ok = data != nullptr && info.size > 0 && info.presentationTimeUs == pts;
            if (ok) {
                encoded.assign(data + info.offset, data + info.offset + info.size);
                key = (info.flags & kKeyFrame) != 0;
            }
            AMediaCodec_releaseOutputBuffer(codec, index, false);
            return ok;
        }
    }

    // SPS and PPS, or VPS, SPS and PPS.
    bool parameter_sets(bool screen, std::vector<std::vector<uint8_t>>* sets) {
        AMediaFormat* out = AMediaCodec_getOutputFormat(codec);
        if (out == nullptr) return false;
        std::vector<std::vector<uint8_t>> units;  // an encoder may add others, as SEI
        for (const char* name : {"csd-0", "csd-1"}) {
            void* data = nullptr;
            size_t size = 0;
            if (!AMediaFormat_getBuffer(out, name, &data, &size)) continue;
            for (auto& unit : split_annexb(static_cast<uint8_t*>(data), size)) {
                units.push_back(std::move(unit));
            }
        }
        AMediaFormat_delete(out);
        for (const int type : screen ? std::vector<int>{32, 33, 34} : std::vector<int>{7, 8}) {
            const auto set = std::find_if(units.begin(), units.end(), [&](const auto& unit) {
                return (screen ? (unit[0] >> 1) & 63 : unit[0] & 31) == type;
            });
            if (set == units.end()) return false;
            sets->push_back(*set);
        }
        return true;
    }
};

}  // namespace

void serve_encoder(int fd, bool screen) {
    timeval forever{};
    if (screen) {
        // iOS opens its screen encoder before it has settled the rates, and sends them with the
        // first frame. Without an encoder here it is told so at once.
        if (!has_hardware(screen) || !write_int(fd, 1)) return;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &forever, sizeof(forever));
    }
    int32_t width, height, rate = 30, bits = 0;
    if (!read_int(fd, &width) || !read_int(fd, &height)) return;  // a session with no frame
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096 || ((width | height) & 1)) return;
    if (screen) {
        if (!read_int(fd, &rate) || !read_int(fd, &bits)) return;
    } else {
        bits = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(width) * height * 9, 100000000));
    }
    if (rate <= 0 || rate > 240 || bits <= 0) return;

    Encoder e;
    e.width = width;
    e.height = height;
    e.rate = rate;
    if (!e.start(screen, bits)) return;
    // Admitted only if it returns a frame without looking ahead; until the guest has the
    // parameter sets it can still use its software encoder.
    e.pixels.assign(static_cast<size_t>(width) * height * 3 / 2, 128);
    memset(e.pixels.data(), 16, static_cast<size_t>(width) * height);
    std::vector<std::vector<uint8_t>> sets;
    if (!e.submit(0) || !e.receive(0) || !e.parameter_sets(screen, &sets)) {
        ALOGW("encoder %dx%d gave no first frame", width, height);
        return;
    }
    for (const auto& set : sets) write_int(fd, set.size());
    for (const auto& set : sets) write_full(fd, set.data(), set.size());
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &forever, sizeof(forever));
    ALOGI("%s encoder %dx%d", screen ? "HEVC" : "H.264", width, height);

    // Lets the next input reach the codec while the frame before is still being encoded.
    sem_t queued;
    sem_init(&queued, 0, 0);
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (int frames = 1;; frames++) {
            while (sem_wait(&queued) != 0) {}
            if (done) return;
            if (!e.receive(frames * 1000000LL / rate) || (frames == 1 && !e.key)) break;
            const int32_t size = static_cast<int32_t>(e.encoded.size());
            if (!write_int(fd, e.key ? size : -size) ||
                !write_full(fd, e.encoded.data(), e.encoded.size())) {
                break;
            }
        }
        shutdown(fd, SHUT_RD);
    });
    int64_t frames = 0;
    uint8_t request;
    while (read_full(fd, &request, 1)) {
        int32_t new_bits = 0;
        if (screen && !read_int(fd, &new_bits)) break;
        if (frames == 0 || request != 0 || new_bits > 0) {
            AMediaFormat* change = AMediaFormat_new();
            if (frames == 0 || request != 0) AMediaFormat_setInt32(change, "request-sync", 0);
            if (new_bits > 0) AMediaFormat_setInt32(change, "video-bitrate", e.clamp_bitrate(new_bits));
            AMediaCodec_setParameters(e.codec, change);
            AMediaFormat_delete(change);
        }
        if (!read_full(fd, e.pixels.data(), e.pixels.size())) break;
        if (!e.submit(++frames * 1000000LL / rate)) break;  // the codec shares its bits out by these
        sem_post(&queued);
    }
    done = true;
    sem_post(&queued);
    writer.join();
    sem_destroy(&queued);
    ALOGI("encoder done after %lld frames", static_cast<long long>(frames));
}

}  // namespace igsi
