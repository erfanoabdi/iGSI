// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's TorchLinkState.java and TorchLink.java (https://github.com/tiann/idroid);
// changed 2026-12: in C++, without the tracking of other apps' use of the torch (there are no
// apps here).
//
// The torch as iOS is told it, and the two records of ikernel's torch link (kernel/hostlink.h).
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>

namespace igsi::torch {

constexpr uint32_t kRequestMagic = 0x52544449;  // 'IDTR'
constexpr uint32_t kStatusMagic = 0x53544449;   // 'IDTS'
constexpr uint32_t kRequestOff = 0, kRequestOn = 1, kRequestRelease = 2;
constexpr uint32_t kFlagAvailable = 1, kFlagOn = 2, kFlagHasFlash = 4, kFlagKnown = 8;

struct Request {
    uint32_t magic;
    uint32_t op;
    float level;  // 0..1
};
struct Record {
    uint32_t magic;
    uint32_t flags;
    uint32_t maxStrength;  // 1: on and off only; 0: no flash
    float level;           // 0..1; 0 while off
};
static_assert(sizeof(Request) == 12 && sizeof(Record) == 16);

class State {
  public:
    // maxStrength 0: the device has no flash.
    void configure(int maxStrength) {
        mMax = maxStrength;
        mAvailable = maxStrength > 0;
    }

    int maxStrength() const { return mMax; }
    // iOS turned the torch on and has not turned it off.
    bool owned() const { return mOwned; }

    int strengthFor(float level) const {
        if (mMax <= 1) return 1;
        const long s = lroundf(std::clamp(level, 0.f, 1.f) * mMax);
        return std::clamp<int>(s, 1, mMax);
    }

    // Our own "on" at this strength succeeded.
    void localOn(int strength) {
        mAvailable = mOn = mOwned = mPlannedOn = true;
        mStrength = strength;
    }

    // Before our own "off": Android will report it, unless the torch was off anyway.
    void localOff() {
        if (mPlannedOn || (mOn && mPendingOffs == 0)) mPendingOffs++;
        mOwned = mPlannedOn = mOn = false;
        mStrength = 0;
    }

    // Android refused a request.
    void failed() {
        mOwned = mPlannedOn = mOn = false;
        mPendingOffs = 0;
        mStrength = 0;
    }

    // Android's torch callbacks. false: a late one, not to be passed on.
    bool changed(bool on) {
        mAvailable = true;
        if (!on && mPendingOffs > 0) {
            mPendingOffs--;
            // The report of an earlier "off" arrives after a newer "on".
            if (mPlannedOn) return false;
        } else if (!on) {
            mPlannedOn = false;
        }
        mOn = on;
        if (!on) {
            mStrength = 0;
        } else if (mStrength == 0) {
            mStrength = mMax;
        }
        return true;
    }

    // The camera is in use: Android has put the LED out.
    void unavailable() {
        mAvailable = mOn = mOwned = mPlannedOn = false;
        mPendingOffs = 0;
        mStrength = 0;
    }

    void strengthChanged(int strength) {
        mStrength = std::clamp(strength, 0, mMax);
        mOn = mStrength > 0;
        mAvailable = true;
    }

    // A camera stream with the LED takes the torch's place (camera_link.h), or has let it go.
    void setCamera(bool streaming) {
        mCameraReady = streaming;
        mCameraOn = false;
    }
    // What the stream's capture requests now do with the LED.
    void setCameraOn(bool on) { mCameraOn = mCameraReady && on; }

    Record status() const {
        Record s = {kStatusMagic, kFlagKnown, 0, 0.f};
        if (mMax <= 0) return s;
        s.flags |= kFlagHasFlash;
        s.maxStrength = std::min(mMax, 1024);  // more is no valid record (kMaxStrengthBound)
        if (mCameraReady || mAvailable) s.flags |= kFlagAvailable;
        // The camera's requests leave the LED at its default strength.
        if (mCameraReady ? mCameraOn : mOn) {
            s.flags |= kFlagOn;
            s.level = mCameraReady || mMax == 1
                              ? 1.f
                              : std::clamp(mStrength, 1, mMax) / static_cast<float>(mMax);
        }
        return s;
    }

  private:
    int mMax = 0, mStrength = 0, mPendingOffs = 0;
    bool mAvailable = false, mOn = false, mOwned = false, mPlannedOn = false;
    bool mCameraReady = false, mCameraOn = false;
};

// false: not a request. An "on" without a usable level is an "off".
inline bool parse(const void* data, size_t length, Request* r) {
    if (length != sizeof(*r)) return false;
    memcpy(r, data, sizeof(*r));
    if (r->magic != kRequestMagic || r->op > kRequestRelease) return false;
    if (r->op == kRequestOn && !(isfinite(r->level) && r->level > 0.f)) r->op = kRequestOff;
    return true;
}

}  // namespace igsi::torch
