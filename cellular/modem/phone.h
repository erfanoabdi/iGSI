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
};

}  // namespace igsi::modem
