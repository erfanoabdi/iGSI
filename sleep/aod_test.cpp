// SPDX-License-Identifier: GPL-3.0-or-later
// aod.h: m igsi-sleep-aod-test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "aod.h"

using namespace igsi::aod;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    EXPECT(state("") == kNone && state("0") == kNone);
    EXPECT(state("1") == kDrawing);
    EXPECT(state("r1") == 1 && state("r42") == 42);
    EXPECT(state("r") == kDrawing);

    EXPECT(wakeAt(120) == 178);
    EXPECT(wakeAt(177) == 178);
    EXPECT(wakeAt(178) == 178);  // already there: holding() takes over
    EXPECT(clockWake(178, 178) && clockWake(177, 178) && clockWake(180, 178));
    EXPECT(!clockWake(150, 178) && !clockWake(181, 178) && !clockWake(178, 0));

    {  // woken at :58 with the last picture at rest; iOS draws at :00, at rest a second later
        Minute m;
        EXPECT(!m.holding(150, 0, 3));
        EXPECT(m.holding(178, 1000, 3));
        EXPECT(m.holding(179, 2000, 3));
        EXPECT(m.holding(180, 3000, 3));
        EXPECT(m.holding(180, 3200, kDrawing));
        EXPECT(!m.holding(181, 4200, 4));
        EXPECT(!m.holding(181, 4400, 4));
    }
    {  // nothing drawn: the cap
        Minute m;
        EXPECT(m.holding(178, 0, 3));
        EXPECT(m.holding(183, kCapMs - 1, 3));
        EXPECT(!m.holding(184, kCapMs, 3));
        EXPECT(!m.holding(185, kCapMs + 100, 3));
        EXPECT(m.holding(238, 60000, 3));  // and the next minute again
    }
    {  // drawing across the minute: what rests after it counts
        Minute m;
        EXPECT(m.holding(179, 0, kDrawing));
        EXPECT(m.holding(180, 1000, kDrawing));
        EXPECT(!m.holding(182, 3000, 5));
    }
    {  // the capped wake before the boundary's end is not begun anew
        Minute m;
        EXPECT(m.holding(178, 0, 3));
        EXPECT(!m.holding(179, kCapMs, 3));
        EXPECT(!m.holding(179, kCapMs + 200, 3));
    }
    {  // the clock set back an hour: forgotten
        Minute m;
        EXPECT(m.holding(7198, 0, 3));
        EXPECT(!m.holding(3600, 1000, 3));
    }
    printf(gFailed ? "%d failed\n" : "passed\n", gFailed);
    return gFailed != 0;
}
