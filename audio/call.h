// SPDX-License-Identifier: GPL-3.0-or-later
//
// What Android's audio policy is told for a call and for a Bluetooth headset's voice link, as
// system_server's AudioService tells it. Plain C++, so that call_test.cpp runs anywhere.
#pragma once

#include <math.h>
#include <stdlib.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "wired.h"

namespace igsi::audio {

// Where the others say what is going on (system properties).
constexpr char kCallProperty[] = "igsi.call";            // "1": a call has sound (cellular/)
constexpr char kMuteProperty[] = "igsi.call.mute";       // "1": iOS's mute button (cellular/)
constexpr char kSpeakerProperty[] = "igsi.call.speaker";  // "1": iOS's call is on speaker (bridge.cpp)
constexpr char kScoProperty[] = "igsi.bluetooth.sco";    // "AA:BB:CC:DD:EE:FF nb|wb" (bluetooth/)
constexpr char kVolumeProperty[] = "igsi.audio.volume";  // iOS's level in percent (bridge.cpp)
constexpr char kCallVolumeProperty[] = "igsi.audio.call_volume";  // and its level for calls

constexpr int kVolumeSteps = 15;

// A headset's voice link; no address: none.
struct Sco {
    std::string address;
    bool wideband = false;
    bool operator==(const Sco&) const = default;
};

inline Sco parseSco(const std::string& s) {
    if (s.size() != 20 || s[17] != ' ') return {};
    const std::string band = s.substr(18);
    if (band != "nb" && band != "wb") return {};
    return {s.substr(0, 17), band == "wb"};
}

struct State {
    bool call = false;
    bool muted = false;
    bool speaker = false;  // the speaker button
    Sco sco;
    int volume = 75;      // percent, the media's
    int callVolume = -1;  // percent; -1: iOS has not said one
    Wired wired;
};

inline int parseVolume(const std::string& s) {
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return 75;
    return std::min(100, atoi(s.c_str()));
}

inline int parseCallVolume(const std::string& s) { return s.empty() ? -1 : parseVolume(s); }

// The step of a call's volume: iOS's level for calls, never silent. Until iOS has said one, the
// upper half of the scale from the media volume, with which a call is still heard.
inline int voiceIndex(int callPercent, int mediaPercent) {
    if (callPercent >= 0) {
        return std::clamp(static_cast<int>(lround(callPercent * kVolumeSteps / 100.0)), 1,
                          kVolumeSteps);
    }
    constexpr int kLowest = (kVolumeSteps + 1) / 2;
    return std::clamp(
            kLowest + static_cast<int>(lround(mediaPercent * (kVolumeSteps - kLowest) / 100.0)),
            kLowest, kVolumeSteps);
}

// The volume record's level (bridge.cpp): 0..1 the media's, 2..3 calls' (the guest's driver).
struct Level {
    bool call = false;
    int percent = -1;  // -1: not a level
};

inline Level parseLevel(float v) {
    if (v >= 0 && v <= 1) return {false, static_cast<int>(lround(v * 100))};
    if (v >= 2 && v <= 3) return {true, static_cast<int>(lround((v - 2) * 100))};
    return {};
}

// What else the guest's driver says on the volume link, past the levels: 4/5, iOS's call is
// off/on the speaker; 6/7, what iOS plays now comes from its speaker/receiver.
struct Flag {
    bool value;
};

inline std::optional<Flag> parseFlag(float v, float off) {
    if (v == off) return Flag{false};
    if (v == off + 1) return Flag{true};
    return {};
}

inline std::optional<Flag> parseCallSpeaker(float v) { return parseFlag(v, 4); }
inline std::optional<Flag> parseReceiver(float v) { return parseFlag(v, 6); }

// What the host says to the guest's driver on the same link, on connecting and on a change: 10,
// nothing is plugged in; 11, headphones are. The driver answers with all of the above.
inline float hostHello(const Wired& wired) { return 10 + wired.any(); }

// Where the sound of calls is to go. kDefault: Android's choice, which is the earpiece, or
// headphones where there are some.
enum class Output { kDefault, kSpeaker, kSco };

class Policy {
  public:
    virtual ~Policy() = default;
    virtual void phoneState(bool inCall) = 0;
    virtual void scoDevices(const std::string& address, bool connected) = 0;
    // A jack's devices or a USB card's (one of the two is set).
    virtual void wiredDevices(const Wired& wired, bool connected) = 0;
    virtual void halParameters(const std::string& pairs) = 0;
    // The device for calls, and what follows them. The address is a headset's.
    virtual void prefer(Output output, const std::string& address) = 0;
    virtual void voiceVolume(int index) = 0;
    virtual void micMute(bool muted) = 0;
};

class CallAudio {
  public:
    // Tells `policy` what differs from what it was told last.
    void apply(const State& want, Policy& policy) {
        const bool callEnds = !want.call && (!mCall || *mCall);
        if (callEnds) policy.phoneState(false);

        // The jack and the USB card each on their own: one comes and goes while the other stays.
        const Wired jack{want.wired.jack};
        const Wired usb{kNoJack, want.wired.card, want.wired.device, want.wired.usbMic};
        for (auto [now, last] : {std::pair{jack, &mJack}, std::pair{usb, &mUsb}}) {
            if (*last == now) continue;
            if (*last && (*last)->any()) policy.wiredDevices(**last, false);
            if (now.any()) policy.wiredDevices(now, true);
            *last = now;
        }

        if (!mSco || *mSco != want.sco) {
            // Also when nothing is known: the HAL may still have an earlier link's.
            if (!mSco || !mSco->address.empty()) {
                prefer(policy, Output::kDefault, "");
                policy.halParameters("BT_SCO=off");
                policy.halParameters("A2dpSuspended=false");
                if (mSco) policy.scoDevices(mSco->address, false);
            }
            if (!want.sco.address.empty()) {
                policy.scoDevices(want.sco.address, true);
                policy.halParameters(std::string("bt_headset_nrec=on;bt_wbs=") +
                                     (want.sco.wideband ? "on" : "off"));
                policy.halParameters("A2dpSuspended=true");
                policy.halParameters("BT_SCO=on");
                prefer(policy, Output::kSco, want.sco.address);
            }
            mSco = want.sco;
            mVolume.reset();  // the level is kept for each device
        }

        // A headset's link comes first: iOS moves the call to the speaker by dropping it.
        if (want.sco.address.empty()) {
            prefer(policy, want.call && want.speaker ? Output::kSpeaker : Output::kDefault, "");
        }

        // Before the mode, so that a call does not start at another level.
        if (want.call || !want.sco.address.empty()) {
            const int index = voiceIndex(want.callVolume, want.volume);
            if (mVolume != index) policy.voiceVolume(index);
            mVolume = index;
        } else if (mVolume && *mVolume != kVolumeSteps) {
            // Back to full: what iOS plays to its receiver outside calls has iOS's level applied
            // to the samples already (bridge.cpp).
            policy.voiceVolume(kVolumeSteps);
            mVolume = kVolumeSteps;
        }

        if (want.call && (!mCall || !*mCall)) policy.phoneState(true);
        mCall = want.call;

        // The microphone's mute is the whole phone's: it is off outside a call, whatever is
        // left in the property, and whatever an earlier run left.
        const bool muted = want.call && want.muted;
        if (mMuted != muted) policy.micMute(muted);
        mMuted = muted;
    }

    // audioserver is new, or this process: nothing is known of what it was told.
    void reset() {
        mCall.reset();
        mSco.reset();
        mVolume.reset();
        mMuted.reset();
        mJack.reset();
        mUsb.reset();
        mOutput.reset();
    }

  private:
    void prefer(Policy& policy, Output output, const std::string& address) {
        if (mOutput == output && mAddress == address) return;
        policy.prefer(output, address);
        mOutput = output;
        mAddress = address;
    }

    std::optional<bool> mCall;
    std::optional<Sco> mSco;
    std::optional<int> mVolume;
    std::optional<bool> mMuted;
    std::optional<Wired> mJack, mUsb;
    std::optional<Output> mOutput;
    std::string mAddress;
};

}  // namespace igsi::audio
