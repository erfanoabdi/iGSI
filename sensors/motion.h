// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's MotionAxes.java and AmbientLight.java
// (https://github.com/tiann/idroid); changed 2026-12: in C++.
//
// Android's sensor readings in iOS's terms. The axes are the same (x to the right, y to the top
// of the screen, z out of it) on a portrait screen; on a landscape one (rotation 3, Android's
// Surface.ROTATION_270) they are turned.
#pragma once

#include <math.h>

namespace igsi::motion {

constexpr float kG = 9.80665f;
constexpr float kInvSqrt2 = 0.70710678f;

// The rotation from the sensors' axes to the portrait screen iOS has: 0, or 3 where the
// device's natural orientation is landscape.
inline int portraitRotation(int width, int height) { return width > height ? 3 : 0; }

inline void remap(int rotation, const float in[3], float out[3]) {
    const float x = in[0], y = in[1];
    out[0] = rotation == 3 ? y : x;
    out[1] = rotation == 3 ? -x : y;
    out[2] = in[2];
}

// An attitude quaternion [x, y, z, w] (as the sensor event has it) in the screen's axes.
inline void remapQuaternion(int rotation, const float q[4], float out[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    if (rotation == 3) {
        out[0] = (x + y) * kInvSqrt2;
        out[1] = (y - x) * kInvSqrt2;
        out[2] = (z + w) * kInvSqrt2;
        out[3] = (w - z) * kInvSqrt2;
    } else {
        out[0] = x, out[1] = y, out[2] = z, out[3] = w;
    }
}

// From Android's world (x east, y north, z up) to iOS's compass one (x north, y west, z up).
inline void enuToNwu(const float q[4], float out[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    out[0] = (x + y) * kInvSqrt2;
    out[1] = (y - x) * kInvSqrt2;
    out[2] = (z - w) * kInvSqrt2;
    out[3] = (w + z) * kInvSqrt2;
}

// Tilt-compensated magnetic heading, degrees [0, 360) from north, of an east-north-up attitude:
// where the top of the screen points, blending to where the back looks as the device comes
// upright.
inline float heading(const float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float ry0 = 2 * (x * y - w * z), ry1 = 1 - 2 * (x * x + z * z), ry2 = 2 * (y * z + w * x);
    const float rz0 = 2 * (x * z + w * y), rz1 = 2 * (y * z - w * x);
    float east = ry0, north = ry1;
    if (ry2 > 0.7f) {
        const float t = fminf(1, (ry2 - 0.7f) / 0.25f);
        east = (1 - t) * ry0 - t * rz0;
        north = (1 - t) * ry1 - t * rz1;
    } else if (ry2 < -0.7f) {
        const float t = fminf(1, (-ry2 - 0.7f) / 0.25f);
        east = (1 - t) * ry0 + t * rz0;
        north = (1 - t) * ry1 + t * rz1;
    }
    if (hypotf(east, north) < 1e-5f) return 0;
    const float deg = atan2f(east, north) * 180 / static_cast<float>(M_PI);
    return deg < 0 ? deg + 360 : deg >= 360 ? deg - 360 : deg;
}

// iOS's compass calibration level (0: do not report, 2 low, 4 medium, 5 high) and the heading's
// accuracy in degrees, from the calibrated magnetometer's accuracy (0..3, -1: not heard from
// yet) and the rotation vector's heading accuracy (radians, <= 0: it has none).
inline int compassCalibration(int magAccuracy, float headingAccuracy, float* degrees) {
    if (isfinite(headingAccuracy) && headingAccuracy > 0) {
        const float estimate = headingAccuracy * 180 / static_cast<float>(M_PI);
        if (estimate > 90 || magAccuracy == 0) return 0;
        *degrees = fmaxf(10, estimate);
        return *degrees <= 15 ? 5 : *degrees <= 25 ? 4 : 2;
    }
    if (magAccuracy <= 0) return 0;
    const int level = magAccuracy >= 3 ? 5 : magAccuracy == 2 ? 4 : 2;
    *degrees = level == 5 ? 10 : level == 4 ? 15 : 25;
    return level;
}

// Whether a proximity reading (cm) means near. Most sensors are on/off, reading 0 or their
// range, which their resolution is (some 1 cm, some 5); ones that measure read near below
// 5 cm, as Android's screen lock takes it.
inline bool proximityNear(float distance, float resolution) {
    return distance < (resolution >= 1 ? fminf(resolution, 5) : 5);
}

// Lying or held, from the accelerometer (m/s^2): 5 face up, 6 face down, 0 held up, else what
// `held` was (moving, or in between).
inline int flat(const float a[3], int held) {
    const float xy2 = a[0] * a[0] + a[1] * a[1], z2 = a[2] * a[2], total = xy2 + z2;
    if (total < 0.64f * kG * kG || total > 1.44f * kG * kG) return held;
    if (xy2 > 0.25f * total) return 0;
    if (z2 > 0.81f * total) return a[2] > 0 ? 5 : 6;
    return held;
}

// UIDeviceOrientation: 1 portrait, 2 upside down, 3 landscape with the top to the left, 4 to
// the right, 5 face up, 6 face down. `a` in the screen's axes; `held` what it was, 0: nothing
// yet. There is no framework to take the screen's rotation from, so it is gravity's alone, and
// turns only once it is clearly past the diagonal.
inline int orientation(const float a[3], int held) {
    const int f = flat(a, held >= 5 ? held : 0);
    if (f) return f;
    const float x = a[0], y = a[1];
    // Too little in the screen's plane to tell, or in between lying and held.
    if (x * x + y * y < 0.2f * kG * kG) return held ? held : 1;
    if (fabsf(y) > 1.3f * fabsf(x)) return y > 0 ? 1 : 2;
    if (fabsf(x) > 1.3f * fabsf(y)) return x > 0 ? 3 : 4;
    return held >= 1 && held <= 4 ? held : fabsf(y) >= fabsf(x) ? (y > 0 ? 1 : 2) : (x > 0 ? 3 : 4);
}

// Daylight's CIE XYZ (6504 K) at `lux`: Android's light sensor gives no colour, and daylight is
// what True Tone leaves as it is.
inline void lightXyz(float lux, float out[3]) {
    constexpr float x = 0.31271f, y = 0.32913f;
    out[0] = x / y * lux;
    out[1] = lux;
    out[2] = (1 - x - y) / y * lux;
}

}  // namespace igsi::motion
