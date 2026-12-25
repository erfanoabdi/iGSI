// SPDX-License-Identifier: GPL-3.0-or-later
// watch.h: m igsi_watch_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "watch.h"

using namespace igsi::watch;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    EXPECT(trigger(true, false, true) == kDetector);
    EXPECT(trigger(false, true, false) == kDetector);
    EXPECT(trigger(false, false, true) == kBatched);
    EXPECT(trigger(false, false, false) == kNone);

    float from[3] = {};
    const float flat[3] = {0, 0, 9.8f}, nudged[3] = {1.5f, 0, 9.7f}, side[3] = {9.8f, 0, 0};
    const float falling[3] = {0, 0, 0.1f};
    EXPECT(turned(from, flat));  // the first reading
    EXPECT(!turned(from, flat));
    EXPECT(!turned(from, nudged));
    EXPECT(!turned(from, falling));
    EXPECT(turned(from, side));
    EXPECT(!turned(from, side));
    EXPECT(turned(from, flat));
    printf(gFailed ? "%d failed\n" : "passed\n", gFailed);
    return gFailed != 0;
}
