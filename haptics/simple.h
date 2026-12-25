// SPDX-License-Identifier: GPL-3.0-or-later
// What hapticd.cpp plays, on a vibrator without compositions: the HIDL HAL's. It turns on, off,
// to an amplitude if it can, and knows some effects, but says which only when asked to play them.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>

#include "detector.h"

namespace igsi::haptics {

constexpr int kLongMs = 10000;   // a vibration's pulse, renewed before it ends
constexpr float kSharpHz = 180;  // iOS's taps above this are sharp ones

// The strength played for one iOS asks for. iOS's light taps (the keyboard's, a switch's) are
// a few percent of full scale, which a motor plays below what a hand feels: a floor and a
// square root keep the order of strengths and make the lightest one felt (Haptics.java).
inline float felt(float strength) {
    return 0.3f + 0.7f * sqrtf(std::clamp(strength, 0.f, 1.f));
}

// The HAL's numbers for them, AIDL and HIDL.
enum class Tap { kClick = 0, kTick = 2, kHeavyClick = 5 };

inline Tap tapFor(float strength) {
    return strength < 0.45f ? Tap::kTick : strength < 0.85f ? Tap::kClick : Tap::kHeavyClick;
}

struct SimpleVibrator {
    virtual ~SimpleVibrator() = default;
    virtual void on(int ms) = 0;
    virtual void off() = 0;
    virtual void amplitude(uint8_t level) = 0;  // 1 to 255
    // How long it takes, in ms; 0: the vibrator does not have it.
    virtual int perform(Tap effect) = 0;
    virtual int64_t now() = 0;  // ms
};

class SimplePlayer : public Sink {
  public:
    SimplePlayer(SimpleVibrator* vibrator, bool amplitude)
        : mVibrator(vibrator), mAmplitude(amplitude) {}

    void tap(float strength, float hz) override {
        mSustained = false;  // a tap takes the motor from a vibration
        rest();
        const Tap effect = tapFor(strength);
        bool& missing = mMissing[static_cast<int>(effect)];
        if (!missing) {
            const int ms = mVibrator->perform(effect);
            if (ms > 0) {
                mUntil = mVibrator->now() + ms;
                return;
            }
            missing = true;  // not asked for again
        }
        pulse(mAmplitude ? (hz >= kSharpHz ? 8 : 12) : lroundf(8 + 14 * strength), strength);
    }

    void sustain(float strength, float) override {
        // What plays already is left running: each pulse starts the motor anew.
        if (mSustained && mUntil - mVibrator->now() > 2 * kAgainMs) {
            if (mAmplitude) mVibrator->amplitude(level(strength));
            return;
        }
        rest();
        pulse(kLongMs, strength);
        mSustained = true;
    }

    void sustainEnd() override {
        if (mSustained) rest();
        mSustained = false;
    }

  private:
    static uint8_t level(float strength) { return lroundf(255 * felt(strength)); }

    // HIDL's on() is only for a motor at rest.
    void rest() {
        if (mUntil > mVibrator->now()) mVibrator->off();
        mUntil = 0;
    }

    // The amplitude second: drivers forget it when they are turned on.
    void pulse(int ms, float strength) {
        mVibrator->on(ms);
        if (mAmplitude) mVibrator->amplitude(level(strength));
        mUntil = mVibrator->now() + ms;
    }

    SimpleVibrator* const mVibrator;
    const bool mAmplitude;
    bool mMissing[6] = {};
    bool mSustained = false;
    int64_t mUntil = 0;  // when what plays ends by itself
};

}  // namespace igsi::haptics
