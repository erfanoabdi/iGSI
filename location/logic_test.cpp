// SPDX-License-Identifier: GPL-3.0-or-later
// logic.h's rules: m igsi_location_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "logic.h"

using namespace igsi::location;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    State s;
    EXPECT(!shouldRun(s));  // iOS not running
    s.linked = true;
    EXPECT(!shouldRun(s));  // iOS has not said
    s.pref = "1";
    EXPECT(shouldRun(s));
    s.wanted = 0;
    EXPECT(!shouldRun(s));
    s.wanted = -1;
    s.screen = "0";
    EXPECT(!shouldRun(s));
    s.pref = "always";
    EXPECT(shouldRun(s));
    s.pref = "0";
    s.screen = "1";
    EXPECT(!shouldRun(s));
    s.pref = "";
    s.wanted = 0;
    EXPECT(!shouldRun(s));
    s.wanted = 1;
    EXPECT(shouldRun(s));
    s.system = "pad";
    EXPECT(shouldRun(s));
    s.system = "mac";
    EXPECT(!shouldRun(s));
    s.pref = "always";
    EXPECT(!shouldRun(s));

    Fix f;
    Record r;
    EXPECT(!makeRecord(f, &r));  // no position
    f.latitude = 91;
    f.longitude = 0;
    EXPECT(!makeRecord(f, &r));
    f.latitude = 1;
    f.longitude = 2;
    EXPECT(makeRecord(f, &r));
    EXPECT(r.magic == kFixMagic);
    EXPECT(isnan(r.report.fix.altitude));
    EXPECT(r.report.fix.horizontal_accuracy == 65);
    EXPECT(r.report.fix.vertical_accuracy == -1);
    EXPECT(r.report.fix.speed == -1 && r.report.fix.course == -1);
    f.speed = 0.5f;
    f.course = 90;
    EXPECT(makeRecord(f, &r) && r.report.fix.speed == 0.5f && r.report.fix.course == -1);
    f.speed = 2;
    f.course = -90;
    EXPECT(makeRecord(f, &r) && r.report.fix.course == 270);
    f.course = 360;
    EXPECT(makeRecord(f, &r) && r.report.fix.course == 0);

    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
