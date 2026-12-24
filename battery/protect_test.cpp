// SPDX-License-Identifier: GPL-3.0-or-later
// protect.h's rules: m idroid_battery_protect_test, or with any C++17 compiler on its own.

#include <stdio.h>
#include <initializer_list>

#include "protect.h"

using namespace idroid::protect;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static Reading empty() {
    Reading r;
    r.present = r.levelKnown = true;
    r.level = 0;
    r.status = kDischarging;
    r.temperature = 300;
    r.millivolts = 3400;
    return r;
}

int main() {
    EXPECT(judge(Reading{}) == Reason::kNone);  // no data at all
    EXPECT(judge(empty()) == Reason::kEmpty);

    Reading r = empty();
    r.level = 1;
    EXPECT(judge(r) == Reason::kNone);
    for (int status : {0, 1, kCharging, 5 /* full */}) {
        r = empty();
        r.status = status;
        EXPECT(judge(r) == Reason::kNone);
    }
    r = empty();
    r.status = kNotCharging;
    EXPECT(judge(r) == Reason::kEmpty);
    r.plugged = true;
    EXPECT(judge(r) == Reason::kNone);
    r = empty();
    r.plugged = true;  // a charger too weak to keep up
    EXPECT(judge(r) == Reason::kEmpty);
    r = empty();
    r.levelKnown = false;
    EXPECT(judge(r) == Reason::kNone);
    r = empty();
    r.millivolts = 0;
    EXPECT(judge(r) == Reason::kNone);
    r = empty();
    r.present = false;
    EXPECT(judge(r) == Reason::kNone);
    r = empty();
    r.capacityLevel = kLevelUnknown;
    EXPECT(judge(r) == Reason::kEmpty);
    r.capacityLevel = 3;  // normal: the HAL knows better than a level of 0
    EXPECT(judge(r) == Reason::kNone);
    r.capacityLevel = kLevelCritical;
    r.level = 3;
    EXPECT(judge(r) == Reason::kEmpty);
    r.level = 60;
    EXPECT(judge(r) == Reason::kNone);

    r = empty();
    r.level = 80;
    r.status = kCharging;
    r.temperature = 680;
    EXPECT(judge(r) == Reason::kNone);
    r.temperature = 681;  // too hot, charging or not
    EXPECT(judge(r) == Reason::kHot);
    r.temperature = 32767;
    EXPECT(judge(r) == Reason::kNone);

    Debounce d;
    EXPECT(d.update(Reason::kEmpty, 0) == Reason::kNone);
    EXPECT(d.update(Reason::kEmpty, 60000) == Reason::kNone);  // only the second reading
    EXPECT(d.update(Reason::kEmpty, 60001) == Reason::kEmpty);
    EXPECT(d.update(Reason::kNone, 60002) == Reason::kNone);
    EXPECT(d.update(Reason::kHot, 70000) == Reason::kNone);
    EXPECT(d.update(Reason::kHot, 70001) == Reason::kNone);
    EXPECT(d.update(Reason::kHot, 70002) == Reason::kNone);  // not held long enough
    EXPECT(d.update(Reason::kHot, 80000) == Reason::kHot);

    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
