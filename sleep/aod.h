// SPDX-License-Identifier: GPL-3.0-or-later
// Under iOS's Always-On display the CPU sleeps as an iPhone's does, and is woken for each new
// minute, which iOS's clock draws. iOS's timers run on the CPU's counter and fire within a
// second of a wake, but cannot wake it themselves: the RTC does.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace igsi::aod {

constexpr time_t kEarly = 2;          // seconds awake before the minute
constexpr int64_t kCapMs = 8000;      // the longest a wake for it lasts
constexpr int kNone = 0, kDrawing = -1;  // else: how often the panel has come to rest

// igsi-display's property (display/host.cpp): "0" or unset no Always-On display, "1" it is
// drawing, "rN" the panel keeps the picture by itself for the Nth time.
inline int state(const char* property) {
    if (property[0] == 'r') return atoi(property + 1) > 0 ? atoi(property + 1) : kDrawing;
    return strcmp(property, "1") ? kNone : kDrawing;
}

// When the RTC is to wake the phone for the next minute.
inline time_t wakeAt(time_t wall) { return wall - wall % 60 + 60 - kEarly; }

// Whether a resume at `wall` is the one asked for at `armed`, and nothing else's.
inline bool clockWake(time_t wall, time_t armed) {
    return armed && wall >= armed - 1 && wall <= armed + kEarly;
}

// Awake around a new minute: from just before it until the panel has come to rest again with
// what iOS drew after it.
class Minute {
  public:
    // `wall` in seconds, `ms` since boot, `rest` as state() gives it.
    bool holding(time_t wall, int64_t ms, int rest) {
        // Over, or the clock was set.
        if (mBoundary && (mBoundary - wall > kEarly || wall - mBoundary > 60)) mBoundary = 0;
        if (!mBoundary) {
            if (wall < wakeAt(wall)) return false;
            mBoundary = wakeAt(wall) + kEarly;
            if (mBoundary == mDone) {
                mBoundary = 0;
                return false;
            }
            mSince = ms;
            mSeen = kUnseen;
        }
        bool done = ms - mSince >= kCapMs;
        if (wall >= mBoundary) {
            if (mSeen == kUnseen) mSeen = rest;
            else done |= rest > 0 && rest != mSeen;
        }
        if (done) {
            mDone = mBoundary;
            mBoundary = 0;
        }
        return !done;
    }
    void reset() { mBoundary = 0; }

  private:
    static constexpr int kUnseen = -2;
    time_t mBoundary = 0, mDone = 0;
    int64_t mSince = 0;
    int mSeen = kUnseen;
};

}  // namespace igsi::aod
