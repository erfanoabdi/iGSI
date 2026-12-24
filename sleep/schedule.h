// SPDX-License-Identifier: GPL-3.0-or-later
//
// When iOS next needs the CPU, read from two of its own files (nothing in the guest is
// changed, and nothing of it runs while the phone sleeps):
//
//  - powerd's scheduled power events, /var/preferences/SystemConfiguration/
//    com.apple.AutoWake.plist (or .xml, the name its binary holds): what would set a real
//    iPhone's RTC, whoever asked.
//  - mobiletimerd's alarms and timers, in case powerd does not get that far under ikernel.
//    A repeating alarm's days are not read: it wakes the phone daily at its time, and on a
//    day off iOS does nothing and the phone sleeps again.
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

// Every date anywhere in v.
inline void dates(time_t* best, const Value& v, time_t now) {
    date(best, v, now);
    for (const Value& e : v.array) dates(best, e, now);
    for (const auto& e : v.dict) dates(best, e.second, now);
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

// The next alarm or timer in com.apple.mobiletimerd.plist.
inline time_t clockApp(const Value& root, time_t now) {
    time_t best = kNever;
    for (const char* list : {"MTAlarms", "MTSleepAlarms"}) {
        for (const Value& entry : root.get("MTAlarms").get(list).array) {
            const Value& a = entry.get("$MTAlarm");
            // A snoozed alarm's next ring is a date under a name with "Fire" in it.
            for (const auto& member : a.dict) {
                if (member.first.find("Fire") != std::string::npos) dates(&best, member.second, now);
            }
            const Value &hour = a.get("MTAlarmHour"), &minute = a.get("MTAlarmMinute");
            if (!a.get("MTAlarmEnabled").integer || hour.type != Value::kInt ||
                minute.type != Value::kInt || hour.integer < 0 || hour.integer > 23 ||
                minute.integer < 0 || minute.integer > 59) {
                continue;
            }
            earliest(&best, nextAt(hour.integer, minute.integer, now), now);
        }
    }
    // A running timer's fire time is a date; a stopped or paused one's is an interval.
    for (const Value& entry : root.get("MTTimers").get("MTTimers").array) {
        dates(&best, entry.get("$MTTimer").get("MTTimerFireTime"), now);
    }
    return best;
}

}  // namespace igsi::schedule
