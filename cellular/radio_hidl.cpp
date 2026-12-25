// SPDX-License-Identifier: GPL-3.0-or-later
// The HIDL radio HAL of older vendors, through its first version, which the later ones keep
// answering. Status only: no mobile data.

#define LOG_TAG "igsi-cellular"

#include <android/hardware/radio/1.0/IRadio.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>

#include "radio.h"
#include "stubs_hidl.h"

namespace igsi::cellular {
namespace {

using ::android::sp;
using ::android::hardware::hidl_string;
using ::android::hardware::Return;
using ::android::hardware::Void;
using namespace ::android::hardware::radio::V1_0;

struct Slot {
    Replies replies;
    sp<IRadio> radio;
};

struct Response : stubs::HidlResponse {
    Slot* slot;
    explicit Response(Slot* s) : slot(s) {}

    void onInfo(const RadioResponseInfo& info) override { done(info, {}); }
    void done(const RadioResponseInfo& info, std::any value) {
        if (info.type == RadioResponseType::SOLICITED_ACK_EXP) slot->radio->responseAcknowledgement();
        slot->replies.put(info.serial, static_cast<int>(info.error), std::move(value));
    }
    Return<void> ok(const RadioResponseInfo& info, std::any value) {
        done(info, std::move(value));
        return Void();
    }
    Return<void> getIccCardStatusResponse(const RadioResponseInfo& i, const CardStatus& v) override {
        return ok(i, v);
    }
    Return<void> getSignalStrengthResponse(const RadioResponseInfo& i,
                                           const SignalStrength& v) override {
        return ok(i, v);
    }
    Return<void> getVoiceRegistrationStateResponse(const RadioResponseInfo& i,
                                                   const VoiceRegStateResult& v) override {
        return ok(i, v);
    }
    Return<void> getDataRegistrationStateResponse(const RadioResponseInfo& i,
                                                  const DataRegStateResult& v) override {
        return ok(i, v);
    }
    Return<void> getOperatorResponse(const RadioResponseInfo& i, const hidl_string& longName,
                                     const hidl_string&, const hidl_string&) override {
        return ok(i, std::string(longName));
    }
};

struct Indication : stubs::HidlIndication {
    Slot* slot;
    explicit Indication(Slot* s) : slot(s) {}
    void onType(RadioIndicationType type) override {
        if (type == RadioIndicationType::UNSOLICITED_ACK_EXP) slot->radio->responseAcknowledgement();
    }
};

template <class T>
bool get(Slot& s, int32_t serial, const Return<void>& sent, T* out) {
    if (!sent.isOk()) {
        s.replies.drop(serial);
        return false;
    }
    auto r = s.replies.take(serial);
    if (!r || r->error != 0 || !std::any_cast<T>(&r->value)) return false;
    *out = std::move(*std::any_cast<T>(&r->value));
    return true;
}

class HidlRadio : public Radio {
  public:
    bool open() {
        for (int i = 0; i < kSims; i++) {
            auto s = std::make_unique<Slot>();
            // The first is waited for; a second may be declared by a phone that has one card.
            const std::string name = "slot" + std::to_string(i + 1);
            s->radio = i ? IRadio::tryGetService(name) : IRadio::getService(name);
            if (s->radio == nullptr) break;
            if (!s->radio->setResponseFunctions(new Response(s.get()), new Indication(s.get()))
                         .isOk()) {
                s.release();  // the HAL may hold the callbacks, and they this
                break;
            }
            slots_.push_back(std::move(s));
        }
        return !slots_.empty();
    }

    int slots() const override { return slots_.size(); }

    bool powerOn(int slot) override {
        Slot& s = *slots_[slot];
        const int32_t serial = s.replies.next();
        const auto sent = s.radio->setRadioPower(serial, true);
        auto r = s.replies.take(serial);
        return sent.isOk() && r && r->error == 0;
    }

    bool read(int slot, SimState* out) override {
        Slot& s = *slots_[slot];
        *out = {};
        int32_t n = s.replies.next();
        CardStatus card;
        if (!get(s, n, s.radio->getIccCardStatus(n), &card)) return false;
        if (card.cardState != CardState::PRESENT) return true;
        out->present = true;

        VoiceRegStateResult voice;
        DataRegStateResult data;
        n = s.replies.next();
        const bool haveVoice = get(s, n, s.radio->getVoiceRegistrationState(n), &voice);
        n = s.replies.next();
        const bool haveData = get(s, n, s.radio->getDataRegistrationState(n), &data);
        auto in = [](RegState r) { return r == RegState::REG_HOME || r == RegState::REG_ROAMING; };
        if (!haveVoice && !haveData) return false;
        const bool dataIn = haveData && in(data.regState), voiceIn = haveVoice && in(voice.regState);
        out->registered = dataIn || voiceIn;
        out->dataRegistered = dataIn;
        out->rat = dataIn ? data.rat : voiceIn ? voice.rat : 0;
        if (!out->registered) return true;

        SignalStrength strength;
        n = s.replies.next();
        if (get(s, n, s.radio->getSignalStrength(n), &strength)) {
            Signal v;
            v.gsm = strength.gw.signalStrength;
            v.cdma = strength.cdma.dbm;
            // -dBm in this version.
            if (strength.tdScdma.rscp <= 120) v.tdscdma = 120 - strength.tdScdma.rscp;
            v.lte = strength.lte.rsrp;
            out->bars = bars(out->rat, v);
        }
        n = s.replies.next();
        get(s, n, s.radio->getOperator(n), &out->carrier);
        return true;
    }

  private:
    std::vector<std::unique_ptr<Slot>> slots_;
};

}  // namespace

std::unique_ptr<Radio> hidlRadio() {
    ::android::hardware::configureRpcThreadpool(2, false /* callerWillJoin */);
    auto r = std::make_unique<HidlRadio>();
    if (!r->open()) return nullptr;
    return r;
}

}  // namespace igsi::cellular
