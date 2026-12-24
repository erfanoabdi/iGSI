// SPDX-License-Identifier: GPL-3.0-or-later
// The bytes of iDroid's video links, apart from the codec (tested by protocol_test.cpp).
// Ported from iDroid's AvcProtocol.java and VideoEncoderLink.java (GPL-3.0,
// https://github.com/tiann/idroid). All integers are big-endian.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace igsi::codecs {

using Bytes = std::vector<uint8_t>;

// What avc.sock answers a new session with: 0x80 and the codecs it serves (kernel/avc.h).
constexpr uint8_t kAdmitted = 0x80, kAvc = 1, kHevc = 2;
constexpr uint32_t kMagicAvc = 0x49415631, kMagicHevc = 0x49485631;  // "IAV1", "IHV1"
constexpr size_t kMaxSample = 4 * 1024 * 1024;

inline int clampBitrate(int requested, int min, int max) {
    if (max <= 0 || min > max) return requested;
    return requested < min ? min : requested > max ? max : requested;
}

inline bool validSize(int width, int height) {
    return width > 0 && height > 0 && ((width | height) & 1) == 0 && width <= 4096 &&
           height <= 4096 && width * height <= 4096 * 2304;
}

// H.265 7.3.2.2 and 7.3.3: whether the SPS (a NAL unit without start code) carries 10-bit
// samples. False return: not a 4:2:0 stream of this size at 8 or 10 bits.
inline bool hevcDepth(const uint8_t* nal, size_t size, int width, int height, bool* tenBit) {
    Bytes rbsp;
    int zeros = 0;
    for (size_t i = 2; i < size; i++) {  // past the NAL header
        if (zeros == 2 && nal[i] == 3) {  // emulation prevention
            zeros = 0;
            continue;
        }
        rbsp.push_back(nal[i]);
        zeros = nal[i] == 0 ? zeros + 1 : 0;
    }
    size_t pos = 0;
    bool ok = true;
    auto read = [&](int n) -> uint32_t {
        uint32_t value = 0;
        for (int i = 0; i < n; i++, pos++) {
            if (pos >= rbsp.size() * 8) {
                ok = false;
                return 0;
            }
            value = value << 1 | ((rbsp[pos >> 3] >> (7 - (pos & 7))) & 1);
        }
        return value;
    };
    auto ue = [&]() -> int {
        int n = 0;
        while (ok && read(1) == 0) {
            if (++n > 16) ok = false;
        }
        return ok ? static_cast<int>((1u << n) - 1 + read(n)) : 0;
    };
    int layers = (read(8) >> 1) & 7;
    if (layers > 6) return false;
    pos += 96;  // general profile, compatibility, constraints and level
    int subBits = 0;
    for (int i = 0; i < layers; i++) {
        subBits += read(1) * 88;
        subBits += read(1) * 8;
    }
    if (layers != 0) pos += 2 * (8 - layers) + subBits;
    if (ue() > 15 || ue() != 1) return false;  // the id, then 4:2:0
    int w = ue(), h = ue();
    if (read(1) != 0) {  // conformance window
        int left = ue(), right = ue(), top = ue(), bottom = ue();
        w -= 2 * (left + right);
        h -= 2 * (top + bottom);
    }
    int depth = ue(), chromaDepth = ue();
    if (!ok || w != width || h != height || depth != chromaDepth || (depth != 0 && depth != 2))
        return false;
    *tenBit = depth == 2;
    return true;
}

// Some AVCC streams have SEI, AUD or filler after the last slice, which H.264 counts to the
// next access unit and some decoders then stall on. Returns the length without them.
inline size_t stripTrailingNonVcl(const uint8_t* buf, size_t len) {
    bool seenVcl = false;
    size_t trailing = 0;
    for (size_t i = 0; i + 3 < len;) {
        size_t start = 0;
        if (i + 4 < len && !buf[i] && !buf[i + 1] && !buf[i + 2] && buf[i + 3] == 1)
            start = 4;
        else if (!buf[i] && !buf[i + 1] && buf[i + 2] == 1)
            start = 3;
        if (!start) {
            i++;
            continue;
        }
        int type = buf[i + start] & 31;
        if (type >= 1 && type <= 5) {
            seenVcl = true;
            trailing = 0;
        } else if (seenVcl && (type == 6 || type == 9 || type == 12)) {
            if (!trailing) trailing = i;
        } else {
            trailing = 0;
        }
        i += start + 1;
    }
    return trailing ? trailing : len;
}

// Whether an access unit of the guest's is Annex B, with a sound NAL header for HEVC.
inline bool annexB(const uint8_t* data, size_t size, bool hevc) {
    if (size < 4 || data[0] || data[1] || !(data[2] == 1 || (size >= 5 && !data[2] && data[3] == 1)))
        return false;
    if (!hevc) return true;
    size_t start = data[2] == 1 ? 3 : 4;
    return size >= start + 3 && !(data[start] & 0x81) && !(data[start + 1] & 0xf8) &&
           (data[start + 1] & 7);
}

// A decoder that says its samples are full range: iOS is given video range (420v, x420).
inline void toVideoRange(uint8_t* data, size_t luma, size_t size, bool tenBit) {
    if (!tenBit) {
        for (size_t i = 0; i < size; i++) {
            int peak = i < luma ? 235 : 240;
            data[i] = static_cast<uint8_t>(16 + (data[i] * (peak - 16) + 127) / 255);
        }
        return;
    }
    // P010: the sample is in the high ten bits of a little-endian word.
    for (size_t i = 0; i + 1 < size; i += 2) {
        int sample = (data[i] >> 6) | (data[i + 1] << 2);
        int span = i < luma ? 876 : 896;
        int word = (64 + (sample * span + 511) / 1023) << 6;
        data[i] = static_cast<uint8_t>(word);
        data[i + 1] = static_cast<uint8_t>(word >> 8);
    }
}

// One plane of a decoder's picture (MediaImage2's PlaneInfo).
struct Plane {
    size_t offset;
    int colInc, rowInc;
};

// Copies the picture, cropped at (left, top), out as tight NV12, or P010 with two bytes a
// sample. False: a plane does not lie within the buffer.
inline bool packPicture(const uint8_t* src, size_t size, const Plane (&planes)[3], int left,
                        int top, int width, int height, int bytes, Bytes* out) {
    size_t row = static_cast<size_t>(width) * bytes;
    out->resize(row * height * 3 / 2);
    const uint8_t* start[3];
    for (int p = 0; p < 3; p++) {
        const Plane& plane = planes[p];
        int sub = p ? 2 : 1, cols = width / sub, rows = height / sub;
        if (plane.colInc < bytes || plane.rowInc <= 0 || left < 0 || top < 0) return false;
        uint64_t at = plane.offset + static_cast<uint64_t>(top / sub) * plane.rowInc +
                      static_cast<uint64_t>(left / sub) * plane.colInc;
        if (at + static_cast<uint64_t>(rows - 1) * plane.rowInc +
                    static_cast<uint64_t>(cols - 1) * plane.colInc + bytes > size)
            return false;
        start[p] = src + at;
    }
    uint8_t* dst = out->data();
    for (int y = 0; y < height; y++, dst += row) {
        const uint8_t* line = start[0] + static_cast<size_t>(y) * planes[0].rowInc;
        if (planes[0].colInc == bytes) {
            memcpy(dst, line, row);
        } else {
            for (int x = 0; x < width; x++)
                memcpy(dst + x * bytes, line + x * planes[0].colInc, bytes);
        }
    }
    bool interleaved = planes[1].colInc == 2 * bytes && planes[2].colInc == 2 * bytes &&
                       planes[1].rowInc == planes[2].rowInc && start[2] == start[1] + bytes;
    for (int y = 0; y < height / 2; y++, dst += row) {
        const uint8_t* u = start[1] + static_cast<size_t>(y) * planes[1].rowInc;
        const uint8_t* v = start[2] + static_cast<size_t>(y) * planes[2].rowInc;
        if (interleaved) {
            memcpy(dst, u, row);
            continue;
        }
        for (int x = 0; x < width / 2; x++) {
            memcpy(dst + 2 * x * bytes, u + x * planes[1].colInc, bytes);
            memcpy(dst + (2 * x + 1) * bytes, v + x * planes[2].colInc, bytes);
        }
    }
    return true;
}

// The NAL units of an Annex B buffer (an encoder's csd), without their start codes.
inline std::vector<Bytes> nalUnits(const uint8_t* data, size_t size) {
    auto next = [&](size_t from) {
        for (size_t i = from; i + 3 <= size; i++)
            if (!data[i] && !data[i + 1] && data[i + 2] == 1) return i;
        return size;
    };
    std::vector<Bytes> units;
    for (size_t at = next(0); at < size;) {
        size_t begin = at + 3, end = next(begin);
        at = end;
        while (end > begin && !data[end - 1]) end--;  // a four-byte start code's first zero
        if (end > begin) units.emplace_back(data + begin, data + end);
    }
    return units;
}

// The encoder's parameter sets as the guest takes them: VPS, SPS, PPS for HEVC, one SPS and
// one PPS for AVC. Empty: not all there, or more than that for AVC.
inline std::vector<Bytes> parameterSets(const Bytes& csd, bool hevc) {
    std::vector<Bytes> units = nalUnits(csd.data(), csd.size()), sets(hevc ? 3 : 2);
    for (Bytes& unit : units) {
        int type = hevc ? unit[0] >> 1 & 63 : unit[0] & 31;
        int slot = hevc ? type - 32 : type - 7;
        if (slot >= 0 && slot < static_cast<int>(sets.size()) && sets[slot].empty())
            sets[slot] = std::move(unit);
        else if (!hevc)
            return {};
    }
    for (const Bytes& set : sets)
        if (set.empty()) return {};
    return sets;
}

}  // namespace igsi::codecs
