// SPDX-License-Identifier: GPL-3.0-or-later
// watch.h: m igsi_battery_watch_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "watch.h"

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    // Charging on USB, as the phone is beside a computer.
    idroid::battery::Report r = {80, idroid::battery::kStatusCharging, 2, 1, 300, 4200, 900, 3000, 5};
    igsi::onItsBattery(&r);
    EXPECT(r.status == 3 && r.plugged == 0 && r.current == -900);
    EXPECT(r.percent == 80 && r.present == 1 && r.temperature == 300 && r.voltage == 4200 &&
           r.charge == 3000 && r.cycles == 5);
    igsi::onItsBattery(&r);
    EXPECT(r.current == -900);
    if (!gFailed) printf("PASS\n");
    return gFailed != 0;
}
