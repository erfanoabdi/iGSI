// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>

#include "protocol.h"

using namespace igsi::codecs;

int main() {
    assert(clampBitrate(5, 10, 20) == 10 && clampBitrate(30, 10, 20) == 20);
    assert(clampBitrate(30, 0, 0) == 30);
    assert(validSize(1920, 1080) && !validSize(1919, 1080) && !validSize(4096, 4096));

    // An IDR slice with a trailing SEI, which goes; an SEI before the slice stays.
    const uint8_t au[] = {0, 0, 1, 6, 9, 0, 0, 1, 0x65, 1, 2, 0, 0, 1, 6, 3};
    assert(stripTrailingNonVcl(au, sizeof au) == 11);
    assert(stripTrailingNonVcl(au, 11) == 11);
    assert(annexB(au, sizeof au, false));

    // Main profile SPS of a 1920x1080 8-bit stream (coded 1920x1088, cropped).
    const uint8_t sps[] = {0x42, 0x01, 0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00,
                           0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0xa0, 0x03, 0xc0, 0x80, 0x10, 0xe5,
                           0x96, 0x56, 0x69, 0x24, 0xca, 0xf0};
    bool ten = true;
    assert(hevcDepth(sps, sizeof sps, 1920, 1080, &ten) && !ten);
    assert(!hevcDepth(sps, sizeof sps, 1280, 720, &ten));
    assert(!hevcDepth(sps, 10, 1920, 1080, &ten));

    // A 4x2 picture, cropped from a 6x4 buffer with stride 8: interleaved and planar chroma.
    uint8_t buffer[48];
    for (int i = 0; i < 48; i++) buffer[i] = i;
    Plane nv12[3] = {{0, 1, 8}, {32, 2, 8}, {33, 2, 8}};
    Bytes out;
    assert(packPicture(buffer, 48, nv12, 2, 2, 4, 2, 1, &out));
    assert((out == Bytes{18, 19, 20, 21, 26, 27, 28, 29, 42, 43, 44, 45}));
    Plane planar[3] = {{0, 1, 8}, {32, 1, 4}, {40, 1, 4}};
    assert(packPicture(buffer, 48, planar, 0, 0, 4, 2, 1, &out));
    assert((out == Bytes{0, 1, 2, 3, 8, 9, 10, 11, 32, 40, 33, 41}));
    assert(!packPicture(buffer, 40, nv12, 2, 2, 4, 2, 1, &out));

    uint8_t full[] = {0, 255, 0, 255};
    toVideoRange(full, 2, 4, false);
    assert(full[0] == 16 && full[1] == 235 && full[2] == 16 && full[3] == 240);
    uint8_t full10[] = {0xc0, 0xff, 0xc0, 0xff};  // 1023 twice
    toVideoRange(full10, 2, 4, true);
    assert((full10[0] | full10[1] << 8) == 940 << 6 && (full10[2] | full10[3] << 8) == 960 << 6);

    Bytes avc = {0, 0, 0, 1, 0x67, 1, 0, 0, 0, 1, 0x68, 2};
    auto sets = parameterSets(avc, false);
    assert(sets.size() == 2 && sets[0] == (Bytes{0x67, 1}) && sets[1] == (Bytes{0x68, 2}));
    Bytes hevc = {0, 0, 0, 1, 0x40, 1, 0, 0, 0, 1, 0x42, 1, 0, 0, 0, 1, 0x44, 1};
    assert(parameterSets(hevc, true).size() == 3);
    assert(parameterSets(avc, true).empty());

    puts("ok");
}
