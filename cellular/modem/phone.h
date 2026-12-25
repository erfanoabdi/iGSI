// SPDX-License-Identifier: GPL-3.0-or-later
// What the radio HAL says of the SIM slots, and what the modem may ask of it.
//
// Numbers and messages go through here: nothing of them is ever logged.
#pragma once
#include <stdint.h>

#include <optional>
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

// The mobile data connection there is, as main.cpp has it.
struct DataLink {
    uint32_t seq = 0;  // the newest DataWish this answers
    bool up = false;   // a data call of the radio's
    int slot = 0;
    std::string apn;
    uint32_t address = 0, gateway = 0;  // IPv4, 192.0.2.1 as 0xc0000201
    std::vector<uint32_t> dns;
    int prefix = 32, mtu = 0;
    bool operator==(const DataLink&) const = default;
};

// An APN as iOS names it. Never logged.
struct IosApn {
    std::string apn, user, password;
    int auth = 0;  // 0 none, 1 PAP, 2 CHAP, 3 either: the HAL's and QMI's numbers alike
    bool operator==(const IosApn&) const = default;
};

// What iOS wants of mobile data (modem/data.h).
struct DataWish {
    std::optional<bool> enabled[kSlots];  // Settings' Cellular Data switch, as said for each SIM
    int line = -1;                // the SIM iOS has for data; -1: not said yet
    uint32_t seq = 0;             // counts the connections iOS has asked for
    bool held = false;            // iOS has a connection open, or is waiting for one
    int slot = 0;                 // ... over this SIM
    bool roaming = false;         // ... asked for while roaming: Data Roaming is on
    IosApn apn;                   // ... with this APN; empty: ours to choose
    bool operator==(const DataWish&) const = default;
};

// A PIN operation exactly as the user typed it. Never logged, never repeated.
struct PinRequest {
    enum Op { kVerify, kUnblock, kChange, kProtect } op = kVerify;
    int number = 1;        // PIN 1 or PIN 2
    bool enable = false;   // kProtect
    std::string value;     // the PIN, the PUK (kUnblock), the old PIN (kChange)
    std::string newValue;  // kUnblock, kChange
    std::string aid;       // the card's application, in hex
};

struct PinResult {
    bool answered = false;  // the HAL answered
    int error = 0;          // its RadioError: 0 done, 3 wrong password
    int retries = -1;       // tries left of what was asked; -1: not said
};

struct Phone {
    Slot slots[kSlots];
    DataLink data;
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
    // Once: a PIN is a try the card counts.
    virtual PinResult pin(int /* slot */, const PinRequest& /* request */) { return {}; }
    // The in-call mute button.
    virtual bool setMute(int /* slot */, bool /* muted */) { return false; }
    // True: the card answered, with its status words.
    virtual bool simIo(int /* slot */, const SimIo& /* io */, uint8_t* /* sw1 */, uint8_t* /* sw2 */,
                       std::vector<uint8_t>* /* data */) {
        return false;
    }
};

}  // namespace igsi::modem
