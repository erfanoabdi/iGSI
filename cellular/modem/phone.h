// SPDX-License-Identifier: GPL-3.0-or-later
// What the radio HAL says of the SIM slots, and what the modem may ask of it.
//
// Numbers and messages go through here: nothing of them is ever logged.
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

namespace igsi::modem {

constexpr int kSlots = 2;

// A call as the HAL has it (its CallState: 0 active, 1 holding, 2 dialing, 3 alerting,
// 4 incoming, 5 waiting).
struct Call {
    uint8_t index = 0;  // the HAL's GSM index, which is QMI's call id too
    uint8_t state = 0;
    bool incoming = false;
    std::string number;
    bool operator==(const Call&) const = default;
};

// An application of the card, in the HAL's numbers, which are QMI's but for the state.
struct App {
    uint8_t type = 0, state = 0;  // the HAL's AppType and AppState
    uint8_t pin1 = 0, pin2 = 0;   // PinState
    bool pin1Replaced = false;
    std::vector<uint8_t> aid;
    bool operator==(const App&) const = default;
};

// A command to the card, as the HAL's IccIo has it. Path and AID in hex.
struct SimIo {
    int command = 0, file = 0, p1 = 0, p2 = 0, p3 = 0;
    std::string path, aid;
};

struct Slot {
    bool known = false;    // the HAL has said something of this slot
    bool present = false;  // a SIM card
    bool registered = false;
    bool data = false;  // registered for data
    bool roaming = false;
    int rat = 0;  // the HAL's RadioTechnology
    uint16_t mcc = 0, mnc = 0;
    std::string carrier;
    // 0: not known.
    int rssi = 0, rsrp = 0, rsrq = 0;  // dBm, dBm, dB
    std::vector<Call> calls;
    std::vector<App> apps;
    int gsmApp = -1, cdmaApp = -1;  // of `apps`: the one the line is
    uint8_t universalPin = 0;
    bool operator==(const Slot&) const = default;
};

struct Phone {
    Slot slots[kSlots];
    bool operator==(const Phone&) const = default;
};

// What only the radio can do. The calls block; false: it did not.
class Backend {
  public:
    virtual ~Backend() = default;
    // `pdu` as TS 27.005 has it: the service centre's address with its length, then the TPDU.
    virtual bool sendSms(int /* slot */, const std::vector<uint8_t>& /* pdu */, uint16_t* /* ref */) {
        return false;
    }
    // Only after iOS has said so: until then the network holds on to the message.
    virtual bool ackSms(int /* slot */, bool /* stored */) { return false; }
    // *index: the new call's, 0 where the HAL has not listed it yet.
    virtual bool dial(int /* slot */, const std::string& /* number */, int* /* index */) {
        return false;
    }
    virtual bool answerCall(int /* slot */) { return false; }
    virtual bool hangup(int /* slot */, int /* index */) { return false; }
    // The in-call mute button.
    virtual bool setMute(int /* slot */, bool /* muted */) { return false; }
    // True: the card answered, with its status words.
    virtual bool simIo(int /* slot */, const SimIo& /* io */, uint8_t* /* sw1 */, uint8_t* /* sw2 */,
                       std::vector<uint8_t>* /* data */) {
        return false;
    }
};

}  // namespace igsi::modem
