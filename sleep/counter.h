// SPDX-License-Identifier: GPL-3.0-or-later
//
// iOS's clocks, the wall clock too, run on the CPU's counter (iDroid's kernel/commpage.cpp).
// On most chips that counts on while the phone is suspended. Where it stops, iOS would be late
// by as long as the phone slept, and so would its alarms.
#pragma once

#include <stdint.h>

namespace igsi::counter {

struct Sample {
    uint64_t ticks = 0;
    int64_t awake = 0;  // CLOCK_MONOTONIC, ns
    int64_t boot = 0;   // CLOCK_BOOTTIME, ns
};

// Ticks per ns between two samples without a suspend in between: CNTFRQ_EL0 is wrong on some.
inline double rate(const Sample& a, const Sample& b) {
    return b.awake > a.awake ? double(b.ticks - a.ticks) / double(b.awake - a.awake) : 0;
}

// Whether the counter stood still for most of the suspend between the two.
inline bool stopped(const Sample& a, const Sample& b, double rate) {
    const double awake = double(b.awake - a.awake), slept = double(b.boot - a.boot) - awake;
    return rate > 0 && slept > 1e9 && double(b.ticks - a.ticks) < rate * (awake + slept / 2);
}

}  // namespace igsi::counter
