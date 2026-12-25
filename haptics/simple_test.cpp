// SPDX-License-Identifier: GPL-3.0-or-later
// simple.h: m igsi_haptics_simple_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include <string>
#include <utility>

#include "simple.h"

using namespace igsi::haptics;

struct Fake : SimpleVibrator {
    std::string did;
    int64_t clock = 1000;
    bool effects = false;
    void on(int ms) override { did += "on" + std::to_string(ms) + " "; }
    void off() override { did += "off "; }
    void amplitude(uint8_t level) override { did += "a" + std::to_string(level) + " "; }
    int perform(Tap effect) override {
        did += "e" + std::to_string(static_cast<int>(effect)) + " ";
        return effects ? 10 : 0;
    }
    int64_t now() override { return clock; }
    std::string take() { return std::exchange(did, ""); }
};

static int gFailed = 0;
#define EXPECT(x, y)                                                              \
    do {                                                                          \
        const std::string got = x;                                                \
        if (got != (y)) printf("line %d: %s\n", __LINE__, got.c_str()), gFailed++; \
    } while (0)

int main() {
    {  // effects, by strength
        Fake v;
        v.effects = true;
        SimplePlayer p(&v, true);
        for (float strength : {0.1f, 0.5f, 1.f}) p.tap(strength, 150), v.clock += 100;
        EXPECT(v.take(), "e2 e0 e5 ");
        p.tap(0.5f, 150);
        p.tap(0.5f, 150);  // before the last one's end
        EXPECT(v.take(), "e0 off e0 ");
    }
    {  // none: each is tried once, then pulses
        Fake v;
        SimplePlayer p(&v, true);
        p.tap(1, 150);
        EXPECT(v.take(), "e5 on12 a255 ");
        v.clock += 100;
        p.tap(1, 300);
        EXPECT(v.take(), "on8 a255 ");
        v.clock += 100;
        p.tap(0, 300);
        EXPECT(v.take(), "e2 on8 a77 ");
    }
    {  // no amplitude: the length says how strong
        Fake v;
        SimplePlayer p(&v, false);
        p.tap(1, 150);
        v.clock += 100;
        p.tap(0, 150);
        EXPECT(v.take(), "e5 on22 e2 on8 ");
    }
    {  // a vibration: one pulse, renewed before it ends
        Fake v;
        SimplePlayer p(&v, true);
        p.sustain(1, 150);
        v.clock += 1000;
        p.sustain(0, 150);
        EXPECT(v.take(), "on10000 a255 a77 ");
        v.clock += 7500;
        p.sustain(1, 150);
        EXPECT(v.take(), "off on10000 a255 ");
        p.sustainEnd();
        p.sustainEnd();
        EXPECT(v.take(), "off ");
    }
    {  // a tap ends it, and the next strength starts it again
        Fake v;
        v.effects = true;
        SimplePlayer p(&v, false);
        p.sustain(1, 150);
        p.tap(0.5f, 150);
        v.clock += 50;
        p.sustain(1, 150);
        EXPECT(v.take(), "on10000 off e0 on10000 ");
    }
    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
