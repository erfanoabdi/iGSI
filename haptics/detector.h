// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's HapticDetector.java (https://github.com/tiann/idroid); changed 2026-12:
// in C++, without the path for vendor tap players.
//
// Finds the events in an actuator's waveform. iOS renders a tap as a cycle or a few of a sine,
// at the pitch its sharpness asks for (80 to 300 Hz), and a longer vibration as one that goes
// on, with exact silence between. A tap is told at the end of its first half-wave, 2 to 8 ms
// in, which has both its strength and its pitch. What goes on and does not die away as a tap's
// ringing does is a vibration, told as it starts, whenever its strength changes, every kAgainMs
// at the least, and as it ends.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <algorithm>

namespace igsi::haptics {

struct Sink {
    virtual ~Sink() = default;
    // A tap: its strength, 0..1, and its pitch in Hz.
    virtual void tap(float strength, float hz) = 0;
    // A vibration starts, or goes on with this strength.
    virtual void sustain(float strength, float hz) = 0;
    virtual void sustainEnd() = 0;
};

// The longest a sink has no word of a vibration that goes on.
constexpr int kAgainMs = 1000;

class Detector {
  public:
    Detector(int rate, Sink* sink) : mRate(rate), mSink(sink) {}

    // 16-bit little-endian samples.
    void feed(const uint8_t* pcm, size_t length) {
        for (size_t i = 0; i + 1 < length; i += 2) {
            sample(static_cast<int16_t>(pcm[i] | pcm[i + 1] << 8));
        }
    }

    // An event is under way: silence is still to end it.
    bool active() const { return mStarted >= 0; }

    // No more samples come, and none said that the event is over.
    void end() {
        if (mStarted < 0) return;
        // A faint first cycle may still be waiting for a stronger one when records stop.
        if (mTapPeak == 0 && mPreviousPeak > kFaint / 2) tap(mPreviousPeak, mPitch);
        if (mSustained) mSink->sustainEnd();
        mStarted = -1;
    }

  private:
    static constexpr int kFloor = 250;      // of 32768: below, silence
    static constexpr float kFull = 24000;   // a tap of intensity 1
    static constexpr int kFaint = 1500;     // a first half-wave below may only lead in to the tap
    static constexpr int kLeadMs = 12;      // for this long
    static constexpr int kRattleMs = 4;     // a click of fast swings has had its top
    static constexpr int kQuietMs = 8;      // silence that ends an event
    static constexpr int kSteadyMs = 24;    // a tap has lost much of its strength by then
    static constexpr int kAttackMs = 15;    // between two taps' starts, at least
    static constexpr int kUpdateMs = 30;    // between two strengths of a vibration
    static constexpr float kSteady = 0.7f;  // of its highest in kUpdateMs: less, and it is dying
    static constexpr int kSwingMs = 2;      // without a sample above the floor: between half-waves
    static constexpr float kLowestHz = 60, kHighestHz = 400;

    int64_t ms(int n) const { return static_cast<int64_t>(n) * mRate / 1000; }

    void sample(int v) {
        const int64_t t = mNow++;
        const int level = abs(v);
        if (level >= kFloor) mLastLoud = t;
        if (mStarted < 0) {
            if (level < kFloor) return;
            mStarted = mLobeStart = mLastTap = mWindowStart = t;
            mLobePeak = mPreviousPeak = mTapPeak = mWindowPeak = 0;
            mLobeSign = v < 0 ? -1 : 1;
            mSustained = false;
            mPitch = 0;
        } else if (t - mLastLoud > ms(kQuietMs)) {
            end();
            return;
        }
        if (mTapPeak == 0 && mPreviousPeak >= kFaint && t - mStarted >= ms(kRattleMs)) {
            tap(mPreviousPeak, mPitch);
        }
        const int sign = level < kFloor ? 0 : v < 0 ? -1 : 1;
        if (sign != mLobeSign && mLobeSign != 0) endLobe(t);
        if (sign != mLobeSign) {
            mLobeSign = sign;
            mLobeStart = t;
            mLobePeak = 0;
        }
        if (level > mLobePeak) {
            mLobePeak = level;
            mLobeTop = t;
        }
        mWindowPeak = std::max(mWindowPeak, level);
        if (mTapPeak != 0 && t - mWindowStart >= ms(kUpdateMs)) {
            const int latest = std::max(mPreviousPeak, mLobePeak);
            if (mSustained) {
                sustain(t, mWindowPeak);
            } else if (t - mLastLoud <= ms(kSwingMs) && latest >= kSteady * mWindowPeak) {
                sustain(t, latest);
            } else {
                mWindowPeak = 0;
                mWindowStart = t;
            }
        }
    }

    void tap(int peak, float hz) {
        mSink->tap(std::min(1.f, peak / kFull), hz);
        mLastTap = mLobeStart;
        mTapPeak = peak;
        mWindowPeak = 0;  // what follows is judged without it
        mWindowStart = mNow;
    }

    void sustain(int64_t t, int peak) {
        const float strength = std::min(1.f, peak / kFull);
        if (!mSustained || fabsf(strength - mTold) > 0.08f || t - mToldAt >= ms(kAgainMs)) {
            mSink->sustain(strength, mPitch);
            mTold = strength;
            mToldAt = t;
        }
        mSustained = true;
        mWindowPeak = 0;
        mWindowStart = t;
    }

    // A half-wave is over: the first of an event that is not faint is a tap, and so is one that
    // jumps out of it.
    void endLobe(int64_t t) {
        // From its top down: the way up is the attack's too, and longer.
        const float hz = std::clamp(mRate / 4.f / std::max<int64_t>(1, t - mLobeTop), kLowestHz,
                                    kHighestHz);
        mPitch = mPitch == 0 ? hz : mPitch + (hz - mPitch) / 8;
        const bool first = mTapPeak == 0;
        const int highest = first ? std::max(mLobePeak, mPreviousPeak) : mLobePeak;
        if (first && ((highest < kFaint && t - mStarted < ms(kLeadMs)) ||
                      (hz >= kHighestHz && t - mStarted < ms(kRattleMs)))) {
            mPreviousPeak = highest;
            return;
        }
        if (first || (t - mLastTap >= ms(kAttackMs) && mLobePeak > 2 * mPreviousPeak && !mSustained)) {
            tap(highest, hz);
        } else if (!mSustained && t - mLastTap >= ms(kSteadyMs) &&
                   mLobePeak >= 0.75f * std::max(mTapPeak, mPreviousPeak)) {
            sustain(t, mLobePeak);
        }
        mPreviousPeak = mLobePeak;
    }

    const int mRate;
    Sink* const mSink;
    int64_t mNow = 0;       // samples so far
    int64_t mStarted = -1;  // the event's first sample; -1: none
    int64_t mLastLoud = 0;  // the last sample above the floor
    int64_t mLastTap = 0;   // when the last tap of this event began
    int64_t mLobeStart = 0, mLobeTop = 0;  // the half-wave under way, and where it is highest
    int mLobePeak = 0, mLobeSign = 0;
    int mPreviousPeak = 0;  // the half-wave before
    int mTapPeak = 0;       // the first of the last tap
    bool mSustained = false;
    int mWindowPeak = 0;    // since the last strength told
    int64_t mWindowStart = 0, mToldAt = 0;
    float mTold = 0, mPitch = 0;
};

}  // namespace igsi::haptics
