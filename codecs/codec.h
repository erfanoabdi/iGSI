// SPDX-License-Identifier: GPL-3.0-or-later
// The phone's hardware codecs through the NDK: MediaCodec's list, which mediaserver holds, and
// Codec2 behind it. No framework, and nothing of a vendor's.
#pragma once

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaCodecInfo.h>
#include <media/NdkMediaCodecStore.h>
#include <media/NdkMediaFormat.h>

#include <memory>

namespace igsi::codecs {

constexpr int32_t kColorNv12 = 21, kColorP010 = 54, kColorFlexible = 0x7F420888;
constexpr const char* kMimeAvc = "video/avc";
constexpr const char* kMimeHevc = "video/hevc";

struct FormatDelete {
    void operator()(AMediaFormat* f) const { AMediaFormat_delete(f); }
};
struct CodecDelete {
    void operator()(AMediaCodec* c) const { AMediaCodec_delete(c); }
};
using Format = std::unique_ptr<AMediaFormat, FormatDelete>;
using Codec = std::unique_ptr<AMediaCodec, CodecDelete>;

inline Format videoFormat(const char* mime, int width, int height) {
    Format format(AMediaFormat_new());
    AMediaFormat_setString(format.get(), AMEDIAFORMAT_KEY_MIME, mime);
    if (width) {
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_WIDTH, width);
        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_HEIGHT, height);
    }
    return format;
}

// The hardware codecs that take the format, in the platform's order; call(info) until true.
template <typename Call>
bool forHardware(bool encoder, const AMediaFormat* format, Call call) {
    const AMediaCodecInfo* info = nullptr;
    for (;;) {
        media_status_t status = encoder
                ? AMediaCodecStore_findNextEncoderForFormat(format, &info)
                : AMediaCodecStore_findNextDecoderForFormat(format, &info);
        if (status != AMEDIA_OK || !info) return false;
        if (AMediaCodecInfo_getMediaCodecInfoType(info) != AMediaCodecType_HARDWARE_ACCELERATED ||
            AMediaCodecInfo_isFeatureRequired(info, "secure-playback") > 0 ||
            AMediaCodecInfo_isFeatureRequired(info, "tunneled-playback") > 0)
            continue;
        if (call(info)) return true;
    }
}

}  // namespace igsi::codecs
