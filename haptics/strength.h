// SPDX-License-Identifier: GPL-3.0-or-later
// How strongly and how long hapticd.cpp plays what iOS asks for.
#pragma once

#include <math.h>

#include <algorithm>

namespace igsi::haptics {

constexpr int kLongMs = 10000;   // a vibration's pulse, renewed before it ends
constexpr float kSharpHz = 180;  // iOS's taps above this are sharp ones

// The strength played for one iOS asks for. iOS's light taps (the keyboard's, a switch's) are
// a few percent of full scale, which a motor plays below what a hand feels: a floor and a
// square root keep the order of strengths and make the lightest one felt (Haptics.java).
inline float felt(float strength) {
    return 0.3f + 0.7f * sqrtf(std::clamp(strength, 0.f, 1.f));
}

}  // namespace igsi::haptics
