// SPDX-License-Identifier: GPL-3.0-or-later
#include "frames.h"

#include <stdio.h>
#include <stdlib.h>

using namespace igsi;

#define CHECK(c) \
    if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); return 1; }

int main() {
    const std::vector<Size> sizes = {{640, 480}, {1280, 720}, {1440, 1080}, {1920, 1080},
                                     {1920, 1440}, {4096, 3072}};
    CHECK((select_size(sizes, 1920, 1440) == Size{1920, 1440}));
    CHECK((select_size(sizes, 1920, 1080) == Size{1440, 1080}));
    CHECK((select_size(sizes, 4096, 3072) == Size{4096, 3072}));
    CHECK(select_size(sizes, 100, 100).empty());

    // 4x2, rows padded to 6; U and V interleaved.
    const uint8_t y[] = {0, 1, 2, 3, 99, 99, 4, 5, 6, 7};
    const uint8_t uv[] = {10, 20, 11, 21};
    uint8_t out[12];
    auto convert = [&](int rotation) {
        to_nv12(out, 4, 2, rotation, y, 6, 1, uv, 4, 2, uv + 1, 4, 2);
    };
    auto is = [&](std::vector<uint8_t> want) { return !memcmp(out, want.data(), want.size()); };
    convert(0);
    CHECK(is({0, 1, 2, 3, 4, 5, 6, 7, 10, 20, 11, 21}));
    convert(90);
    CHECK(is({4, 0, 5, 1, 6, 2, 7, 3, 10, 20, 11, 21}));
    convert(180);
    CHECK(is({7, 6, 5, 4, 3, 2, 1, 0, 11, 21, 10, 20}));
    convert(270);
    CHECK(is({3, 7, 2, 6, 1, 5, 0, 4, 11, 21, 10, 20}));

    // A tap in the middle stays in the middle whatever the rotation.
    for (int rotation : {0, 90, 180, 270}) {
        const bool swap = rotation == 90 || rotation == 270;
        const Region r = meter_region(4000, 3000, swap ? 1080 : 1440, swap ? 1440 : 1080,
                                      4096, 4096, rotation, 128 | 8 << 3 | 4);
        CHECK(abs(r.left + r.size / 2 - 2000) < 300 && abs(r.top + r.size / 2 - 1500) < 300);
        CHECK(r.size == 375);
    }

    CHECK(zoom_ratio(0.6f, 2.0f, 0.6f, 10.0f) == 1.2f);
    CHECK(zoom_ratio(1.0f, 20.0f, 0.6f, 10.0f) == 10.0f);
    CHECK(max_guest_zoom(1.0f, 10.0f) == 10.0f);
    CHECK(max_guest_zoom(1.0f, 0.0f) == 1.0f);

    // A 3x and a 5x lens.
    std::vector<TeleStep> tele = {{3.0f, true}, {5.0f, true}};
    CHECK(pick_tele(tele, 0, -1) == -1 && pick_tele(tele, 2.9f, -1) == -1);
    CHECK(pick_tele(tele, 3.0f, -1) == 0 && pick_tele(tele, 2.9f, 0) == 0);
    CHECK(pick_tele(tele, 2.8f, 0) == -1);
    CHECK(pick_tele(tele, 6.0f, -1) == 1 && pick_tele(tele, 4.8f, 1) == 1);
    CHECK(pick_tele(tele, 4.8f, 0) == 0 && pick_tele(tele, 4.0f, 1) == 0);
    tele[1].usable = false;
    CHECK(pick_tele(tele, 6.0f, 1) == 0);
    CHECK((same_shape(sizes, {4096, 3072}, {1920, 1440}) == Size{4096, 3072}));
    CHECK((same_shape({{3264, 2448}, {3264, 1836}, {1920, 1440}}, {4096, 3072}, {1920, 1440}) ==
           Size{3264, 2448}));
    CHECK(same_shape({{1440, 1080}, {3840, 2160}}, {4096, 3072}, {1920, 1440}).empty());

    const uint8_t annexb[] = {0, 0, 0, 1, 0x67, 1, 0, 0, 0, 1, 0x68, 2, 0, 0};
    const auto units = split_annexb(annexb, sizeof(annexb));
    CHECK(units.size() == 2 && units[0].size() == 2 && units[1].size() == 2);
    CHECK(units[0][0] == 0x67 && units[1][0] == 0x68);
    puts("ok");
    return 0;
}
