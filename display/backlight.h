// SPDX-License-Identifier: GPL-3.0-or-later
// The backlight through the lights HAL (AIDL, else HIDL 2.0), for a screen whose composer HAL
// has no brightness of its own: most HIDL composers, where Android does the same.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>

namespace igsi {

// The HAL's colour, a grey, for a brightness from 0 to 1. 0 only for a screen that is off:
// BrightnessSynchronizer's scale starts at 1.
inline uint32_t backlightColor(float level, bool on) {
    const uint32_t grey = on ? 1 + lroundf(254 * std::clamp(level, 0.f, 1.f)) : 0;
    return 0xff000000 | grey << 16 | grey << 8 | grey;
}

// False if no lights HAL took it.
bool setBacklight(float level, bool on);

}  // namespace igsi
