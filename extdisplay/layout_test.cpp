// SPDX-License-Identifier: GPL-3.0-or-later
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

int main() {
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
