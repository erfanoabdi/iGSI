// SPDX-License-Identifier: GPL-3.0-or-later
// fit.h, checked by the compiler: a wrong number does not compile.
#include "fit.h"

#include <initializer_list>

namespace {

constexpr bool is(IgsiBox b, int left, int top, int right, int bottom) {
    return b.left == left && b.top == top && b.right == right && b.bottom == bottom;
}

// All four corners of the box lie in the circle that fills a round screen, `size` across.
constexpr bool inCircle(IgsiBox b, int size) {
    for (int64_t x : {b.left, b.right}) {
        for (int64_t y : {b.top, b.bottom}) {
            // In halves of a pixel, from the middle; a pixel's rounding is let through.
            const int64_t dx = 2 * x - size, dy = 2 * y - size;
            if (dx * dx + dy * dy > int64_t(size + 2) * (size + 2)) return false;
        }
    }
    return true;
}

constexpr bool point(int turns, float across, float down, float x, float y) {
    float px = -1, py = -1;
    igsi_fit_point(turns, across, down, &px, &py);
    return px == x && py == y;
}

// The pictures: an iPhone's, an iPad mini's, a Mac's, a watch's, a TV's and HomeView's.

// An iPhone's fills any screen, never turned: as before there were tablets here.
static_assert(igsi_fit_turns(1170, 2532, 1080, 2400) == 0);
static_assert(igsi_fit_turns(1170, 2532, 2560, 1600) == 0);
static_assert(is(igsi_fit_box(1170, 2532, 1080, 2400, 0), 0, 0, 1080, 2400));
static_assert(is(igsi_fit_box(1170, 2532, 2560, 1600, 0), 0, 0, 2560, 1600));

// An iPad's: upright on a phone and on a tablet that is upright, with bars.
static_assert(igsi_fit_turns(1488, 2266, 1080, 2400) == 0);
static_assert(igsi_fit_turns(1488, 2266, 1600, 2560) == 0);
static_assert(is(igsi_fit_box(1488, 2266, 1080, 2400, 0), 0, 378, 1080, 2022));
static_assert(is(igsi_fit_box(1488, 2266, 1600, 2560, 0), 0, 62, 1600, 2498));
// On its side on a landscape tablet, where it is as large as on an upright one.
static_assert(igsi_fit_turns(1488, 2266, 2560, 1600) == 3);
static_assert(is(igsi_fit_box(1488, 2266, 2560, 1600, 0), 62, 0, 2498, 1600));
static_assert(igsi_fit_turns(1488, 2266, 2160, 1440) == 3);

// A Mac's and a TV's: turned clockwise on an upright screen only.
static_assert(igsi_fit_turns(2560, 1600, 1080, 2400) == 1);
static_assert(igsi_fit_turns(3840, 2160, 2560, 1600) == 0);
static_assert(is(igsi_fit_box(3840, 2160, 2560, 1600, 0), 0, 80, 2560, 1520));

// A watch's and HomeView's: never turned.
static_assert(igsi_fit_turns(352, 430, 2560, 1600) == 0);
static_assert(igsi_fit_turns(352, 430, 450, 450) == 0);
static_assert(igsi_fit_turns(1088, 1088, 2560, 1600) == 0);
static_assert(is(igsi_fit_box(352, 430, 402, 476, 0), 6, 0, 395, 476));

// On a round watch the whole picture is in the circle, and nearly as large as that allows.
static_assert(!inCircle(igsi_fit_box(352, 430, 450, 450, 0), 450));
static_assert(inCircle(igsi_fit_box(352, 430, 450, 450, 1), 450));
static_assert(inCircle(igsi_fit_box(352, 430, 480, 480, 1), 480));
static_assert(inCircle(igsi_fit_box(352, 430, 384, 384, 1), 384));
static_assert(inCircle(igsi_fit_box(1088, 1088, 450, 450, 1), 450));
static_assert(igsi_fit_box(352, 430, 450, 450, 1).bottom - igsi_fit_box(352, 430, 450, 450, 1).top > 340);

// Touches: the corners of the box are the picture's own, wherever they have been turned to.
static_assert(point(0, 0, 0, 0, 0) && point(0, 1, 0, 1, 0));
// Clockwise: the picture's top left is at the top right.
static_assert(point(1, 1, 0, 0, 0) && point(1, 1, 1, 1, 0) && point(1, 0, 0, 0, 1));
// The other way: its top left is at the bottom left, its top right at the top left.
static_assert(point(3, 0, 1, 0, 0) && point(3, 0, 0, 1, 0) && point(3, 1, 1, 0, 1));

// No picture yet.
static_assert(is(igsi_fit_box(0, 0, 1600, 2560, 1), 0, 0, 1600, 2560));

}  // namespace

int main() {
    return 0;
}
