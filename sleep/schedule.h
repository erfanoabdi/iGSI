// SPDX-License-Identifier: GPL-3.0-or-later
//
// When iOS next needs the CPU, read from its own files (nothing in the guest is
// changed, and nothing of it runs while the phone sleeps):
//
//  - powerd's scheduled power events, /var/preferences/SystemConfiguration/
//    com.apple.AutoWake.plist (or .xml, the name its binary holds): what would set a real
//    iPhone's RTC, whoever asked.
//  - mobiletimerd's alarms and timers (clockstore.h), in case powerd does not get that far
//    under ikernel.
//
// All times are seconds since 1970.
#pragma once

#include <time.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "plist.h"

namespace igsi::schedule {

using plist::Value;

constexpr double kEpoch2001 = 978307200;
constexpr time_t kNever = 0;

inline void earliest(time_t* best, time_t at, time_t now) {
    if (at > now && (*best == kNever || at < *best)) *best = at;
}

inline void date(time_t* best, const Value& v, time_t now) {
    if (v.type == Value::kDate && std::isfinite(v.real) && std::fabs(v.real) < 4e9) {
        earliest(best, static_cast<time_t>(v.real + kEpoch2001), now);
    }
}

// The next wake among powerd's events ("poweron" ones only power on a phone that is off).
inline time_t autoWake(const Value& root, time_t now) {
    time_t best = kNever;
    for (const char* list : {"wake", "wakepoweron"}) {
        for (const Value& event : root.get(list).array) date(&best, event.get("time"), now);
    }
    return best;
}

// The next time the clock says hour:minute, in the process's time zone (TZ).
inline time_t nextAt(int hour, int minute, time_t now) {
    for (int day = 0; day < 3; day++) {
        tm t{};
        if (!localtime_r(&now, &t)) return kNever;
        t.tm_mday += day;
        t.tm_hour = hour;
        t.tm_min = minute;
        t.tm_sec = 0;
        t.tm_isdst = -1;
        const time_t at = mktime(&t);
        if (at > now) return at;
    }
    return kNever;
}

}  // namespace igsi::schedule
