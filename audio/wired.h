// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is plugged in, for the sound: a jack (input switches) or a USB sound card. Without the
// framework nothing tells audio policy (WiredAccessoryManager and UsbAlsaManager do there).
// Plain C++, so that call_test.cpp runs anywhere.
#pragma once

#include <stdio.h>

#include <string>

namespace igsi::audio {

// "jack card device": jack is 0 none, 1 headphones, 2 headset (with a microphone), 3 line out;
// card -1: no USB sound.
constexpr char kWiredProperty[] = "igsi.audio.wired";

enum Jack { kNoJack, kHeadphones, kHeadset, kLineOut };

struct Wired {
    Jack jack = kNoJack;
    int card = -1, device = 0;  // a USB card's playback device
    bool usbMic = false;        // and it records too
    bool operator==(const Wired&) const = default;
    bool any() const { return jack != kNoJack || card >= 0; }
};

inline Jack jackOf(bool headphone, bool microphone, bool lineOut) {
    if (headphone) return microphone ? kHeadset : kHeadphones;
    return lineOut ? kLineOut : kNoJack;
}

inline std::string formatWired(const Wired& w) {
    char s[64];
    snprintf(s, sizeof s, "%d %d %d %d", w.jack, w.card, w.device, w.usbMic);
    return s;
}

inline Wired parseWired(const std::string& s) {
    int jack, card, device, mic;
    if (sscanf(s.c_str(), "%d %d %d %d", &jack, &card, &device, &mic) != 4 || jack < kNoJack ||
        jack > kLineOut) {
        return {};
    }
    return {static_cast<Jack>(jack), card, device, mic != 0};
}

// audio policy's address of a USB card, as UsbAlsaDevice writes it.
inline std::string usbAddress(int card, int device) {
    char s[48];
    snprintf(s, sizeof s, "card=%d;device=%d", card, device);
    return s;
}

// A playback or capture node of /dev/snd: "pcmC1D0p".
inline bool parsePcm(const char* name, int* card, int* device, bool* capture) {
    char kind, rest;
    if (sscanf(name, "pcmC%dD%d%c%c", card, device, &kind, &rest) != 3) return false;
    *capture = kind == 'c';
    return kind == 'c' || kind == 'p';
}

// Watches both and publishes kWiredProperty, on a thread of its own.
void watchWired();

}  // namespace igsi::audio
