// SPDX-License-Identifier: GPL-3.0-or-later
// Tells the phone's decoder to hand out pictures in decode order, as an iPhone's does: players
// reorder them by their times, and Safari's media source sends no further sample until it has the
// picture of the last one, which a decoder that waits for display order never gives it. The
// stream's parameter set says how far pictures are reordered; it is rewritten to say none.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace igsi::codecs {

namespace sps {

using Nal = std::vector<uint8_t>;

// Reads an RBSP (no emulation prevention) and copies what it read into `out`. Past the end it
// reads zeros and `ok` turns false.
struct Bits {
    const Nal& in;
    Nal out;
    size_t pos = 0, written = 0;
    bool ok = true;

    void put(uint32_t value, int n) {
        for (int i = n - 1; i >= 0; i--, written++) {
            if (written % 8 == 0) out.push_back(0);
            out.back() |= ((value >> i) & 1) << (7 - written % 8);
        }
    }
    void putUe(uint32_t value) {
        int n = 0;
        while ((uint64_t(value) + 1) >> (n + 1)) n++;
        put(0, n);
        put(value + 1, n + 1);
    }
    uint32_t get(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, pos++) {
            ok = ok && pos < in.size() * 8;
            v = v << 1 | (ok ? (in[pos / 8] >> (7 - pos % 8)) & 1 : 0);
        }
        return v;
    }
    uint32_t getUe() {
        int n = 0;
        while (ok && !get(1))
            if (++n > 31) ok = false;
        return ok ? (1u << n) - 1 + get(n) : 0;
    }
    uint32_t copy(int n) {
        uint32_t v = get(n);
        put(v, n);
        return v;
    }
    void skip(int n) {
        while (n > 0 && ok) {
            copy(std::min(n, 32));
            n -= 32;
        }
    }
    uint32_t ue() {
        uint32_t v = getUe();
        putUe(v);
        return v;
    }
    void end() { put(1, 1); }  // the stop bit; the last byte is zero already
};

inline bool hrd(Bits& b) {
    uint32_t count = b.ue() + 1;
    if (count > 32) return false;
    b.skip(8);
    for (uint32_t i = 0; i < count; i++) {
        b.ue();
        b.ue();
        b.copy(1);
    }
    b.skip(20);
    return b.ok;
}

// H.264 7.3.2.1.1 and E.1.1.
inline bool avc(Bits& b) {
    uint32_t profile = b.copy(8);
    b.skip(16);
    b.ue();
    for (uint32_t high : {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135}) {
        if (profile != high) continue;
        uint32_t chroma = b.ue();
        if (chroma == 3) b.copy(1);
        b.ue();
        b.ue();
        b.copy(1);
        if (b.copy(1)) {  // scaling matrices
            for (int i = 0; i < (chroma != 3 ? 8 : 12); i++) {
                if (!b.copy(1)) continue;
                int last = 8, next = 8;
                for (int j = 0; j < (i < 6 ? 16 : 64) && b.ok; j++) {
                    if (next) {
                        uint32_t code = b.ue();
                        int delta = code & 1 ? int((code + 1) / 2) : -int(code / 2);
                        next = (last + delta + 256) % 256;
                    }
                    if (next) last = next;
                }
            }
        }
        break;
    }
    b.ue();
    uint32_t order = b.ue();
    if (order == 0) {
        b.ue();
    } else if (order == 1) {
        b.copy(1);
        b.ue();
        b.ue();
        uint32_t count = b.ue();
        if (count > 255) return false;
        for (uint32_t i = 0; i < count; i++) b.ue();
    }
    uint32_t references = b.ue();
    b.copy(1);
    b.ue();
    b.ue();
    if (!b.copy(1)) b.copy(1);
    b.copy(1);
    if (b.copy(1))
        for (int i = 0; i < 4; i++) b.ue();

    bool vui = b.get(1);
    b.put(1, 1);
    bool restricted = false;
    uint32_t overBoundaries = 1, bytes = 0, bits = 0, horizontal = 16, vertical = 16;
    if (vui) {
        if (b.copy(1) && b.copy(8) == 255) b.skip(32);
        if (b.copy(1)) b.copy(1);
        if (b.copy(1)) {
            b.skip(4);
            if (b.copy(1)) b.skip(24);
        }
        if (b.copy(1)) {
            b.ue();
            b.ue();
        }
        if (b.copy(1)) b.skip(65);
        bool nal = b.copy(1);
        if (nal && !hrd(b)) return false;
        bool vcl = b.copy(1);
        if (vcl && !hrd(b)) return false;
        if (nal || vcl) b.copy(1);
        b.copy(1);
        restricted = b.get(1);
    } else {
        b.put(0, 8);  // nothing else of the VUI
    }
    if (restricted) {
        overBoundaries = b.get(1);
        bytes = b.getUe();
        bits = b.getUe();
        horizontal = b.getUe();
        vertical = b.getUe();
        b.getUe();  // max_num_reorder_frames
        b.getUe();  // max_dec_frame_buffering
    }
    b.put(1, 1);
    b.put(overBoundaries, 1);
    b.putUe(bytes);
    b.putUe(bits);
    b.putUe(horizontal);
    b.putUe(vertical);
    b.putUe(0);
    b.putUe(std::max(references, 1u));
    b.end();
    return b.ok;
}

// H.265 7.3.2.2: the reorder counts come early, the rest is kept bit for bit.
inline bool hevc(Bits& b) {
    b.skip(4);
    uint32_t layers = b.copy(3);  // minus 1
    b.copy(1);
    b.skip(96);
    bool profile[8] = {}, level[8] = {};
    for (uint32_t i = 0; i < layers; i++) {
        profile[i] = b.copy(1);
        level[i] = b.copy(1);
    }
    if (layers) b.skip(2 * (8 - layers));
    for (uint32_t i = 0; i < layers; i++) b.skip((profile[i] ? 88 : 0) + (level[i] ? 8 : 0));
    b.ue();
    if (b.ue() == 3) b.copy(1);
    b.ue();
    b.ue();
    if (b.copy(1))
        for (int i = 0; i < 4; i++) b.ue();
    b.ue();
    b.ue();
    b.ue();
    for (uint32_t i = b.copy(1) ? 0 : layers; i <= layers; i++) {
        b.ue();
        b.getUe();
        b.putUe(0);
        b.ue();
    }
    size_t stop = b.in.size() * 8;
    while (stop && !(b.in[(stop - 1) / 8] & (0x80 >> ((stop - 1) % 8)))) stop--;
    if (!stop || b.pos >= stop) return false;
    b.skip(int(stop - 1 - b.pos));
    b.end();
    return b.ok;
}

// A whole SPS NAL unit, without its start code. Unchanged if it cannot be read.
inline Nal rewrite(const uint8_t* data, size_t size, bool isHevc) {
    Nal original(data, data + size);
    size_t header = isHevc ? 2 : 1;
    if (size <= header) return original;
    Nal rbsp;
    for (size_t i = header, zeros = 0; i < size; i++) {
        if (zeros >= 2 && data[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = data[i] ? 0 : zeros + 1;
        rbsp.push_back(data[i]);
    }
    Bits bits{rbsp, {}};
    if (!(isHevc ? hevc(bits) : avc(bits))) return original;
    Nal out(data, data + header);
    size_t zeros = 0;
    for (uint8_t byte : bits.out) {
        if (zeros >= 2 && byte <= 3) {
            out.push_back(3);
            zeros = 0;
        }
        zeros = byte ? 0 : zeros + 1;
        out.push_back(byte);
    }
    return out;
}

}  // namespace sps

// Rewrites every SPS of an Annex B buffer in place.
inline void decodeOrder(std::vector<uint8_t>& stream, bool isHevc) {
    auto startCode = [&](size_t from) {
        for (size_t i = from; i + 3 <= stream.size(); i++)
            if (!stream[i] && !stream[i + 1] && stream[i + 2] == 1) return i;
        return stream.size();
    };
    for (size_t at = startCode(0); at + 3 < stream.size();) {
        size_t begin = at + 3, next = startCode(begin), end = next;
        while (end > begin && !stream[end - 1]) end--;  // the next start code's zeros
        int type = isHevc ? (stream[begin] >> 1) & 63 : stream[begin] & 31;
        if (end > begin && type == (isHevc ? 33 : 7)) {
            sps::Nal nal = sps::rewrite(stream.data() + begin, end - begin, isHevc);
            stream.erase(stream.begin() + begin, stream.begin() + end);
            stream.insert(stream.begin() + begin, nal.begin(), nal.end());
            next = next - (end - begin) + nal.size();
        }
        at = next;
    }
}

}  // namespace igsi::codecs
