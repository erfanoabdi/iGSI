// SPDX-License-Identifier: GPL-3.0-or-later
// state.h, with cases from iDroid's TorchLinkTest.java: m igsi_torch_test, or with any C++17
// compiler on its own.

#include <stdio.h>

#include "state.h"

using namespace igsi::torch;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static bool on(const State& s) { return s.status().flags & kFlagOn; }

int main() {
    {
        State s;
        s.configure(0);
        EXPECT(s.status().flags == kFlagKnown && s.status().maxStrength == 0);
    }
    State s;
    s.configure(5);
    EXPECT(s.status().flags == (kFlagKnown | kFlagHasFlash | kFlagAvailable));
    EXPECT(s.strengthFor(0.01f) == 1 && s.strengthFor(0.6f) == 3 && s.strengthFor(2.f) == 5);

    s.localOn(3);
    EXPECT(on(s) && s.owned() && s.status().level == 0.6f);
    EXPECT(s.changed(true) && s.status().level == 0.6f);

    // Off and on again, with the report of the "off" arriving late.
    s.localOff();
    EXPECT(!on(s) && !s.owned());
    s.localOn(4);
    EXPECT(!s.changed(false) && on(s) && s.owned());
    EXPECT(s.changed(true) && s.status().level == 0.8f);

    // The camera takes the LED, then gives the torch back.
    s.unavailable();
    EXPECT(!(s.status().flags & kFlagAvailable) && !on(s) && !s.owned());
    EXPECT(s.changed(false) && (s.status().flags & kFlagAvailable) && !on(s));

    // An "off" while off awaits no report: a later "off" from Android is passed on.
    s.localOff();
    s.localOn(1);
    s.localOff();
    EXPECT(s.changed(false));
    s.localOn(2);
    EXPECT(s.changed(false) && !on(s));

    // A camera stream with the LED takes the torch's place, and lets it go.
    s.unavailable();
    s.setCamera(true);
    EXPECT(!on(s) && (s.status().flags & kFlagAvailable));
    s.setCameraOn(true);
    EXPECT(on(s) && s.status().level == 1.f);
    s.setCamera(false);
    s.setCameraOn(true);  // a late answer
    EXPECT(!on(s) && !(s.status().flags & kFlagAvailable));

    Request r = {kRequestMagic, kRequestOn, NAN}, out;
    EXPECT(parse(&r, sizeof(r), &out) && out.op == kRequestOff);
    r.op = 3;
    EXPECT(!parse(&r, sizeof(r), &out));

    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
