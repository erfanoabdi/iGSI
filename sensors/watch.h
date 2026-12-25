// SPDX-License-Identifier: GPL-3.0-or-later
// StandBy with the CPU asleep. An iPhone's motion coprocessor notices a charging phone being
// stood on its side; here a wake-up sensor of the HAL's does, and iOS then gets the
// accelerometer for a while to judge for itself (ambient/guest/).
#pragma once

#include <math.h>

namespace igsi::watch {

// SensorType's numbers (hardware/interfaces/sensors): the NDK's header lacks them.
constexpr int kTiltDetector = 22, kDeviceOrientation = 27;

// How long iOS gets the accelerometer after a move: it wants two seconds of stillness.
constexpr int kWindowMs = 8000;
// A sleeping accelerometer's samples, and how long the HAL may keep them before it wakes us.
constexpr int kBatchSampleUs = 200000, kBatchLatencyUs = 5000000;

// What tells of a move while the CPU sleeps.
enum Trigger {
    kDetector,  // a tilt detector or a device orientation sensor that wakes
    kBatched,   // a wake-up accelerometer, a batch at a time
    kNone,      // nothing: the phone stays awake while it is on power
};

inline Trigger trigger(bool wakingTilt, bool wakingOrientation, bool wakingAccelerometer) {
    return wakingTilt || wakingOrientation ? kDetector : wakingAccelerometer ? kBatched : kNone;
}

// Whether the phone has turned by 25 degrees or more from `from`, which then becomes `to`
// (accelerometer readings; `from` all 0: none yet, which counts).
inline bool turned(float from[3], const float to[3]) {
    const float a = sqrtf(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
    const float b = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    if (b < 1) return false;  // falling: no direction
    const float dot = from[0] * to[0] + from[1] * to[1] + from[2] * to[2];
    if (a >= 1 && dot > 0.906f * a * b) return false;
    for (int i = 0; i < 3; i++) from[i] = to[i];
    return true;
}

}  // namespace igsi::watch
