// SPDX-License-Identifier: GPL-3.0-or-later
// The radio HAL (android.hardware.radio) as igsi-cellular uses it, without the framework.
// AIDL in radio_aidl.cpp, HIDL (older vendors) in radio_hidl.cpp.
#pragma once
#include <any>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "modem/phone.h"
#include "pure.h"

namespace igsi::cellular {

struct SimState {
    bool present = false;  // a SIM card, and the radio on
    bool registered = false;
    bool dataRegistered = false;
    bool roaming = false;  // for calls or data: either means a foreign network
    int rat = 0;  // the HAL's RadioTechnology
    uint8_t bars = 0;
    std::string carrier;
    // For the modem iOS sees (modem/phone.h).
    uint16_t mcc = 0, mnc = 0;
    int rssi = 0, rsrp = 0, rsrq = 0;  // dBm, dBm, dB; 0: not known
    std::vector<igsi::modem::Call> calls;
    std::vector<igsi::modem::App> apps;
    int gsmApp = -1, cdmaApp = -1;
    uint8_t universalPin = 0;
};

inline std::vector<uint8_t> unhex(const std::string& s) {
    auto digit = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        if (digit(s[i]) < 0 || digit(s[i + 1]) < 0) return {};
        out.push_back(digit(s[i]) << 4 | digit(s[i + 1]));
    }
    return out;
}

// Whether the card's application for the line is unlocked.
inline bool ready(const SimState& s) {
    return s.gsmApp >= 0 && s.gsmApp < static_cast<int>(s.apps.size()) && s.apps[s.gsmApp].state == 5;
}

// The calls last listed, for a list that does not come: one lost reply does not end a call.
// Given up after a few, so that a call is not held for ever.
class LastCalls {
  public:
    void listed(const std::vector<igsi::modem::Call>& calls) {
        std::lock_guard lock(mutex_);
        calls_ = calls;
        missed_ = 0;
    }
    std::vector<igsi::modem::Call> missed() {
        std::lock_guard lock(mutex_);
        if (++missed_ > 3) calls_.clear();
        return calls_;
    }

  private:
    std::mutex mutex_;
    std::vector<igsi::modem::Call> calls_;
    int missed_ = 0;
};

// What the HAL says unasked. Called on its threads.
struct Events {
    std::function<void()> changed;  // calls or the network
    std::function<void(int slot, std::vector<uint8_t> pdu)> sms;
};

class Radio : public igsi::modem::Backend {
  public:
    virtual ~Radio() = default;
    virtual int slots() const = 0;
    // False: the HAL did not answer.
    virtual bool read(int slot, SimState* out) = 0;
    virtual bool powerOn(int slot) = 0;
    // The modem's firmware and the slot's IMEI, for the modem iOS sees: never logged.
    virtual bool identity(int /* slot */, std::string* /* firmware */, std::string* /* imei */,
                          std::string* /* svn */) {
        return false;
    }
    virtual bool canData(int) const { return false; }
    // The first six digits of the card's number, for its APN: asked for only then, never logged.
    virtual std::string plmn(int) { return ""; }
    virtual bool startData(int, const SimState&, const Apn&, bool /* roaming */, DataCall*) {
        return false;
    }
    virtual bool dataAlive(int, int /* cid */) { return false; }
    virtual void stopData(int, int /* cid */) {}
};

// The network's number as getOperator gives it: MCC (3 digits), then MNC.
inline void parseNumeric(const std::string& s, uint16_t* mcc, uint16_t* mnc) {
    if (s.size() < 5 || s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos)
        return;
    *mcc = atoi(s.substr(0, 3).c_str());
    *mnc = atoi(s.substr(3).c_str());
}

// Null where the phone has no such HAL. `events` lives as long.
std::unique_ptr<Radio> aidlRadio(const Events* events);
std::unique_ptr<Radio> hidlRadio(const Events* events);

// Turns the HAL's callbacks back into calls that return: by the request's serial number.
class Replies {
  public:
    struct Reply {
        int error;
        std::any value;
    };

    int32_t next() {
        std::lock_guard lock(mutex_);
        const int32_t serial = ++serial_;
        waiting_.insert({serial, std::nullopt});
        return serial;
    }
    // False: nobody waits for it any more.
    bool put(int32_t serial, int error, std::any value = {}) {
        std::lock_guard lock(mutex_);
        auto it = waiting_.find(serial);
        if (it == waiting_.end()) return false;
        it->second = Reply{error, std::move(value)};
        arrived_.notify_all();
        return true;
    }
    // Empty: no answer in time.
    std::optional<Reply> take(int32_t serial, std::chrono::seconds timeout = std::chrono::seconds(5)) {
        std::unique_lock lock(mutex_);
        arrived_.wait_for(lock, timeout, [&] { return waiting_[serial].has_value(); });
        std::optional<Reply> r = std::move(waiting_[serial]);
        waiting_.erase(serial);
        return r;
    }
    // The request was never sent: no answer to wait for.
    void drop(int32_t serial) {
        std::lock_guard lock(mutex_);
        waiting_.erase(serial);
    }

  private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    int32_t serial_ = 0;
    std::map<int32_t, std::optional<Reply>> waiting_;
};

}  // namespace igsi::cellular
