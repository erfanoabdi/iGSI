// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-location's rules and ikernel's records, apart from the HAL so they can be tested on a
// host. The speed and course filters are iDroid's (MotionAxes.java, GPL-3.0,
// https://github.com/tiann/idroid).
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <string>

#include "idroid/kernel/sensors.h"

namespace igsi::location {

using idroid::sensors::Report;

constexpr uint32_t kFixMagic = 0x434c4449;     // 'IDLC', to ikernel (through igsi-battery)
constexpr uint32_t kWantedMagic = 0x574c4449;  // 'IDLW', from it

struct __attribute__((packed)) Record {
    uint32_t magic;
    Report report;
};
static_assert(sizeof(Record) == 48);

struct Wanted {
    uint32_t magic;
    int32_t wanted;  // 1, 0; -1: iOS has not said
};
static_assert(sizeof(Wanted) == 8);

struct State {
    bool linked = false;   // iOS runs (init.svc.igsi-kernel)
    std::string system;    // persist.igsi.system
    std::string screen;    // igsi.screen (igsi-display): iOS's screen
    std::string pref;      // persist.igsi.location: 0, 1, always (locationd.cpp), else as iOS asks
    int wanted = -1;       // what iOS said (Wanted)
};

// Whether the GNSS receiver is to run: not unless iOS is known to want it, or the user chose
// to have it on without that, as iDroid's app has it whenever iOS is in front.
inline bool shouldRun(const State& s) {
    if (!s.linked || s.pref == "0") return false;
    // iDroid's location daemon is in the iPhone's and the iPad's system only.
    if (!s.system.empty() && s.system != "phone" && s.system != "pad") return false;
    if (s.pref == "always") return true;
    return s.screen != "0" && (s.wanted == 1 || (s.wanted < 0 && s.pref == "1"));
}

// A fix as a HAL gives it; NaN for what it does not.
struct Fix {
    double latitude = NAN, longitude = NAN, altitude = NAN;
    float horizontalAccuracy = NAN, verticalAccuracy = NAN, speed = NAN, course = NAN;
    int64_t boottimeNs = 0;
};

// False if there is no position in it. As iDroid's LocationLink.send().
inline bool makeRecord(const Fix& f, Record* out) {
    if (!isfinite(f.latitude) || !isfinite(f.longitude) || fabs(f.latitude) > 90 ||
        fabs(f.longitude) > 180) {
        return false;
    }
    const bool hasSpeed = isfinite(f.speed) && f.speed >= 0;
    Record r = {};
    r.magic = kFixMagic;
    r.report.fix.latitude = f.latitude;
    r.report.fix.longitude = f.longitude;
    r.report.fix.altitude = isfinite(f.altitude) ? static_cast<float>(f.altitude) : NAN;
    r.report.fix.horizontal_accuracy =
            isfinite(f.horizontalAccuracy) && f.horizontalAccuracy > 0 ? f.horizontalAccuracy : 65;
    r.report.fix.vertical_accuracy = isfinite(f.verticalAccuracy) ? f.verticalAccuracy : -1;
    r.report.fix.speed = hasSpeed ? f.speed : -1;
    // A receiver standing still reports a stale or noisy bearing.
    float course = -1;
    if (isfinite(f.course) && hasSpeed && f.speed >= 1) {
        course = fmodf(f.course, 360);
        if (course < 0) course += 360;
        if (course >= 360) course = 0;
    }
    r.report.fix.course = course;
    r.report.boottime_ns = f.boottimeNs;
    *out = r;
    return true;
}

}  // namespace igsi::location
