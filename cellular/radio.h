// SPDX-License-Identifier: GPL-3.0-or-later
// The radio HAL (android.hardware.radio) as igsi-cellular uses it, without the framework.
// AIDL in radio_aidl.cpp, HIDL (older vendors) in radio_hidl.cpp.
#pragma once
#include <any>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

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
};

class Radio {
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

// Null where the phone has no such HAL.
std::unique_ptr<Radio> aidlRadio();
std::unique_ptr<Radio> hidlRadio();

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
