// SPDX-License-Identifier: GPL-3.0-or-later
//
// When to power off for the battery's sake, as system_server's BatteryService did. Plain C++,
// so that protect_test.cpp runs anywhere.
#pragma once

#include <stdint.h>

namespace idroid::protect {

// android.hardware.health's BatteryStatus and BatteryCapacityLevel.
constexpr int kCharging = 2, kDischarging = 3, kNotCharging = 4;
constexpr int kLevelUnsupported = -1, kLevelUnknown = 0, kLevelCritical = 1;

constexpr int kHotTenths = 680;          // BatteryService's default: above 68.0 C
constexpr int kImplausibleTenths = 1500;  // no battery reads this and still reports

struct Reading {
    bool present = false;
    bool levelKnown = false;  // false: `level` is only a default
    int level = 0;            // percent
    int status = 1;           // unknown
    bool plugged = false;
    int temperature = 0;      // tenths of a degree C
    int millivolts = 0;
    int capacityLevel = kLevelUnsupported;
};

enum class Reason { kNone, kEmpty, kHot };

// What one reading asks for. Anything missing or odd asks for nothing.
inline Reason judge(const Reading& r) {
    if (!r.present) return Reason::kNone;
    if (r.temperature > kHotTenths && r.temperature < kImplausibleTenths) return Reason::kHot;
    // A HAL that gave no voltage gave no reading.
    if (!r.levelKnown || r.millivolts <= 0 || r.level < 0) return Reason::kNone;
    // Charging, full and unknown never; "not charging" only with no charger at all.
    if (!(r.status == kDischarging || (r.status == kNotCharging && !r.plugged)))
        return Reason::kNone;
    // BatteryService's rule: a HAL that judges the capacity is believed (with a level that
    // agrees), else the level.
    if (r.capacityLevel == kLevelUnsupported || r.capacityLevel == kLevelUnknown)
        return r.level == 0 ? Reason::kEmpty : Reason::kNone;
    return r.capacityLevel == kLevelCritical && r.level <= 5 ? Reason::kEmpty : Reason::kNone;
}

// A reason must hold, in at least three readings, this long before it counts.
constexpr int64_t kHotHoldMs = 10000, kEmptyHoldMs = 20000;

class Debounce {
  public:
    Reason update(Reason now, int64_t ms) {
        if (now != mPending) {
            mPending = now;
            mSince = ms;
            mCount = 0;
        }
        if (now == Reason::kNone) return now;
        ++mCount;
        const int64_t hold = now == Reason::kHot ? kHotHoldMs : kEmptyHoldMs;
        return mCount >= 3 && ms - mSince >= hold ? now : Reason::kNone;
    }

  private:
    Reason mPending = Reason::kNone;
    int64_t mSince = 0;
    int mCount = 0;
};

}  // namespace idroid::protect
