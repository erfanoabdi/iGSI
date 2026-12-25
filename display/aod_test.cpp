// SPDX-License-Identifier: GPL-3.0-or-later
// aod.h: m igsi_aod_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "aod.h"

using namespace igsi;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    const PanelSupport none, doze{true, false}, both{true, true};
    for (const PanelSupport s : {none, doze, both}) {
        EXPECT(panelState(s, false, false, 0) == kStateOff);
        EXPECT(panelState(s, false, true, 99999) == kStateOff);
        EXPECT(panelState(s, true, false, 99999) == kStateOn);
        EXPECT(panelState(s, true, true, 0) == kStateDrawing);
        EXPECT(panelState(s, true, true, kPanelQuietMs - 1) == kStateDrawing);
        EXPECT(panelMode(s, kStateOff) == kPanelOff);
        EXPECT(panelMode(s, kStateOn) == kPanelOn);
        EXPECT(panelMode(s, kStateDrawing) == kPanelDoze);
    }
    // No word from the vendor: DOZE as before, and never at rest.
    EXPECT(panelState(none, true, true, 99999) == kStateDrawing);
    // DOZE only: drawing, resting, drawing, all in the one mode.
    EXPECT(panelState(doze, true, true, kPanelQuietMs) == kStateResting);
    EXPECT(panelMode(doze, kStateResting) == kPanelDoze);
    EXPECT(panelState(doze, true, true, 0) == kStateDrawing);
    EXPECT(panelState(both, true, true, kPanelQuietMs) == kStateResting);
    EXPECT(panelMode(both, kStateResting) == kPanelDozeSuspend);
    printf(gFailed ? "%d failed\n" : "passed\n", gFailed);
    return gFailed != 0;
}
