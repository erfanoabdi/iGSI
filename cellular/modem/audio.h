// SPDX-License-Identifier: GPL-3.0-or-later
//
// Apple's QMI audio service: what CommCenter tells the modem that carries a call's sound, the
// in-call mute button among it. The call's sound is the phone's, so the radio HAL and audio/
// carry it out. Read from iOS 27.2.1's libCommCenterMCommandDrivers
// (QMIAudioRoutingCommandDriver): its client is of service 0xe1, setVoiceMute() sends message
// 0x003b with one byte in TLV 0x01. Never seen on a phone.
#pragma once
#include <optional>

#include "qmux.h"

namespace igsi::modem {

constexpr uint16_t kAudioSetPath = 0x0020;  // handset or speaker and so on: not followed
constexpr uint16_t kAudioSetMute = 0x003b;

// The response. *mute: what iOS asks for, where this request says.
inline Message answerAudio(const Message& request, std::optional<bool>* mute) {
    Message r = request;
    r.tlvs.clear();
    mute->reset();
    if (request.id == kAudioSetMute) {
        const Bytes value = find(request.tlvs, 0x01);
        if (value.empty()) {
            result(r.tlvs, kQmiInvalidArgument);
        } else {
            *mute = value[0] != 0;
            result(r.tlvs);
        }
    } else if (request.id == kAudioSetPath) {
        result(r.tlvs);
    } else {
        // Vocoder queries and the like: an answer at once, so that nothing waits.
        result(r.tlvs, kQmiInvalidCommand);
    }
    return r;
}

}  // namespace igsi::modem
