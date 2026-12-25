// SPDX-License-Identifier: GPL-3.0-or-later
// backlight.h: m igsi_backlight_test, or with any C++17 compiler on its own.

#include "backlight.h"

#include <stdio.h>

int main() {
    const bool good = igsi::backlightColor(1, true) == 0xffffffff &&
                      igsi::backlightColor(2, true) == 0xffffffff &&
                      igsi::backlightColor(0, true) == 0xff010101 &&
                      igsi::backlightColor(0.5f, true) == 0xff808080 &&
                      igsi::backlightColor(1, false) == 0xff000000;
    puts(good ? "all passed" : "failed");
    return !good;
}
