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

// Where the picture goes on an external screen of screenWidth x screenHeight. `width` x
// `height` is what the picture covers on the phone's screen; `turned` says it lies on its
// side there (a Mac's or a TV's on a screen held upright) and is turned back on this one. The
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
