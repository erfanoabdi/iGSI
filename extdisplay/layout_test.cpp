// SPDX-License-Identifier: GPL-3.0-or-later
#include <math.h>
#include <stdio.h>

#include "layout.h"

using namespace igsi::extdisplay;

static int failures;

static void box(const char* what, Box b, int left, int top, int right, int bottom) {
    if (b.left == left && b.top == top && b.right == right && b.bottom == bottom) return;
    printf("%s: %d,%d,%d,%d\n", what, b.left, b.top, b.right, b.bottom);
    failures++;
}

static void panel(const char* what, Panel p, int width, int height, int ppi) {
    if (p.width == width && p.height == height && p.ppi == ppi) return;
    printf("%s: %dx%d@%d\n", what, p.width, p.height, p.ppi);
    failures++;
}

// Where unproject() puts a point of the screen, within a pixel.
static void point(const char* what, const View& v, int w, int h, float px, float py, float x,
                  float y) {
    float gx, gy;
    unproject(v, w, h, px / w, py / h, &gx, &gy);
    if (fabsf(gx - x) < 0.003f && fabsf(gy - y) < 0.003f) return;
    printf("%s: %f,%f\n", what, gx, gy);
    failures++;
}

static void touches() {
    for (const int scale : {1, 2}) {  // 1080p and 4K
        const int w = 1920 * scale, h = 1080 * scale;
        // Upright, with bars: the corners of the picture, and a point in a bar.
        const View up = view(1170, 2532, false, 0, w, h);
        const Box& b = up.box;
        point("top left", up, w, h, b.left, b.top, 0, 0);
        point("bottom right", up, w, h, b.right, b.bottom, 1, 1);
        point("middle", up, w, h, w / 2, h / 2, 0.5f, 0.5f);
        point("bar", up, w, h, b.left - (b.right - b.left) / 2.f, h / 2, -0.5f, 0.5f);
        // iOS lying down, the picture's right edge up (turned a quarter anticlockwise): its
        // top left is at the screen's bottom left, and it fills the screen's width.
        const View right = view(1170, 2532, false, 3, w, h);
        const float margin = (h - w * 1170.f / 2532) / 2;
        point("right up: top left", right, w, h, 0, h - margin, 0, 0);
        point("right up: top right", right, w, h, 0, margin, 1, 0);
        point("right up: bottom left", right, w, h, w, h - margin, 0, 1);
        // Its left edge up: the other way round.
        const View left = view(1170, 2532, false, 4, w, h);
        point("left up: top left", left, w, h, w, margin, 0, 0);
        point("left up: bottom right", left, w, h, 0, h - margin, 1, 1);
        // Upside down.
        const View over = view(1170, 2532, false, 2, w, h);
        point("over", over, w, h, over.box.left, over.box.top, 1, 1);
    }
}

int main() {
    touches();
    // An iPhone's picture on a monitor: bars at the sides.
    box("phone", place(1220, 2712, false, 1920, 1080), 717, 0, 1202, 1080);
    // A Mac's picture of the monitor's shape, lying on the phone's screen: the whole monitor,
    // in the projection's swapped sides.
    box("mac", place(1080, 1920, true, 1920, 1080), 0, 0, 1080, 1920);
    box("wide", place(1000, 500, false, 1000, 1000), 0, 250, 1000, 750);
    box("none", place(0, 0, false, 1920, 1080), 0, 0, 1920, 1080);
    // An app iOS shows lying down fills the monitor's width, as from an iPhone.
    box("landscape", place(1170, 2532, true, 1920, 1080), 96, 0, 983, 1920);
    if (quarterTurns(false, 0) != 0 || quarterTurns(false, 1) != 0 || quarterTurns(false, 2) != 2 ||
        quarterTurns(false, 3) != 3 || quarterTurns(false, 4) != 1 || quarterTurns(true, 0) != 3) {
        printf("turns\n");
        failures++;
    }
    panel("1080p", macPanel(1920, 1080), 1920, 1080, 320);
    panel("4k", macPanel(3840, 2160), 2560, 1440, 640);
    panel("small", macPanel(800, 480), 1920, 1080, 142);
    printf("%s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
