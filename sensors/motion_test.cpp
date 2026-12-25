// SPDX-License-Identifier: GPL-3.0-or-later
// motion.h: m igsi_motion_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include "motion.h"

using namespace igsi::motion;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static int turn(float x, float y, float z, int held) {
    const float a[3] = {x, y, z};
    return orientation(a, held);
}

int main() {
    EXPECT(turn(0, kG, 0, 0) == 1);
    EXPECT(turn(0, -kG, 0, 1) == 2);
    EXPECT(turn(kG, 0, 0, 1) == 3);
    EXPECT(turn(-kG, 0, 0, 1) == 4);
    EXPECT(turn(0, 0, kG, 1) == 5);
    EXPECT(turn(0, 0, -kG, 1) == 6);
    EXPECT(turn(7, 7, 0, 1) == 1);  // on the diagonal: what it was
    EXPECT(turn(7, 7, 0, 3) == 3);
    EXPECT(turn(0, 0.3f * kG, 0.95f * kG, 1) == 5);
    EXPECT(turn(0, 30, 0, 1) == 1);  // shaken: what it was

    const float v[3] = {1, 2, 3};
    float out[4];
    remap(0, v, out);
    EXPECT(out[0] == 1 && out[1] == 2 && out[2] == 3);
    remap(3, v, out);
    EXPECT(out[0] == 2 && out[1] == -1 && out[2] == 3);

    // Flat with the top to the north: heading 0; top to the east (turned -90 about up): 90.
    const float north[4] = {0, 0, 0, 1}, east[4] = {0, 0, -kInvSqrt2, kInvSqrt2};
    EXPECT(fabsf(heading(north)) < 0.01f);
    EXPECT(fabsf(heading(east) - 90) < 0.01f);

    float degrees = 0;
    EXPECT(compassCalibration(3, -1, &degrees) == 5 && degrees == 10);
    EXPECT(compassCalibration(0, -1, &degrees) == 0);
    EXPECT(compassCalibration(-1, -1, &degrees) == 0);
    EXPECT(compassCalibration(-1, 0.35f, &degrees) == 4);
    EXPECT(compassCalibration(3, 2.0f, &degrees) == 0);

    EXPECT(proximityNear(0, 5) && !proximityNear(5, 5));
    EXPECT(proximityNear(0, 1) && !proximityNear(1, 1) && !proximityNear(5, 1));
    EXPECT(proximityNear(3, 0.1f) && !proximityNear(6, 0.1f));

    float xyz[3];
    lightXyz(100, xyz);
    EXPECT(xyz[1] == 100 && fabsf(xyz[0] - 95.0f) < 0.2f && fabsf(xyz[2] - 108.8f) < 0.2f);
    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
