// SPDX-License-Identifier: GPL-3.0-or-later
// The arithmetic of a second screen, apart from SurfaceFlinger (layout_test.cpp).
#pragma once
#include <math.h>
#include <stdint.h>

#include <algorithm>

namespace igsi::extdisplay {

struct Box {
    int left, top, right, bottom;
};

// How far the phone's picture is turned on an external screen, in clockwise quarter turns
// (ui::Rotation's values). `turned`: it lies on its side on the phone's screen, as a Mac's or a
// TV's on one held upright. Else `orientation` is iOS's interface orientation
// (UIInterfaceOrientation: 3 has the picture's right edge up, 4 its left), 0 where unknown.
inline int quarterTurns(bool turned, int orientation) {
    if (turned) return 3;  // link.c turns it clockwise: back again
    switch (orientation) {
        case 2: return 2;
        case 3: return 3;
        case 4: return 1;
        default: return 0;
    }
}

// Where the picture goes on an external screen of screenWidth x screenHeight. `width` x
// `height` is what the picture covers on the phone's screen; `turned` says it is turned a
// quarter on this one. The
// box is in the display projection's space, which for a turned picture is the screen with its
// sides swapped. Keeps the shape, with bars.
inline Box place(int width, int height, bool turned, int screenWidth, int screenHeight) {
    const int64_t across = turned ? screenHeight : screenWidth;
    const int64_t down = turned ? screenWidth : screenHeight;
    if (width <= 0 || height <= 0) return {0, 0, int(across), int(down)};
    int64_t w = across, h = across * height / width;
    if (h > down) h = down, w = down * width / height;
    const int left = int((across - w) / 2), top = int((down - h) / 2);
    return {left, top, left + int(w), top + int(h)};
}

// The projection of the picture on an external screen: where it goes, and how far turned.
struct View {
    Box box;
    int turns;
};
inline View view(int width, int height, bool turned, int orientation, int screenWidth,
                 int screenHeight) {
    const int turns = quarterTurns(turned, orientation);
    return {place(width, height, turns & 1, screenWidth, screenHeight), turns};
}

// The projection backwards, for a touch on the external screen: a point of the screen (0..1
// each way) as a fraction of what the picture covers on the phone's screen, outside 0..1 in
// the bars.
inline void unproject(const View& view, int screenWidth, int screenHeight, float u, float v,
                      float* x, float* y) {
    const float px = u * screenWidth, py = v * screenHeight;
    float across = px, down = py;  // in the projection's space
    if (view.turns == 1) across = py, down = screenWidth - px;
    if (view.turns == 2) across = screenWidth - px, down = screenHeight - py;
    if (view.turns == 3) across = screenHeight - py, down = px;
    *x = (across - view.box.left) / (view.box.right - view.box.left);
    *y = (down - view.box.top) / (view.box.bottom - view.box.top);
}

struct Panel {
    int width, height, ppi;
};

// A Mac's panel for an external screen, as iDroid makes it: the screen's own shape lying
// down, at most 2560 wide (MacDesktop.resolveLocalGeometry), at the density Android assumes
// of an external screen (DisplayDeviceInfo.setAssumedDensityForExternalDisplay).
inline Panel macPanel(int screenWidth, int screenHeight) {
    int w = std::max(screenWidth, screenHeight), h = std::min(screenWidth, screenHeight);
    int ppi = h * 320 / 1080;
    if (ppi < 120 || ppi > 1000) ppi = 416;
    if (w < 1280 || h < 720) w = 1920, h = 1080;
    if (w > 2560) h = int(lround(h * (2560.0 / w))), w = 2560;
    return {w & ~1, h & ~1, ppi};
}

}  // namespace igsi::extdisplay
