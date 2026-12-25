// SPDX-License-Identifier: GPL-3.0-or-later
// The HIDL radio HAL of older vendors, through its first version, which the later ones keep
// answering: nothing newer is asked for.

#define LOG_TAG "igsi-cellular"

#include <android/hardware/radio/1.0/IRadio.h>
#include <hidl/HidlTransportSupport.h>
#include <hwbinder/ProcessState.h>
#include <log/log.h>

#include "radio.h"
#include "stubs_hidl.h"

namespace igsi::cellular {
namespace {

using ::android::sp;
using ::android::hardware::hidl_string;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;
using namespace ::android::hardware::radio::V1_0;

struct Device {
    std::string imei, svn;
};

// An answer that says only whether.
struct Done {};

struct Retries {
    int32_t left;
};

struct Operator {
    std::string longName, numeric;
};

struct Slot {
    Replies replies;
    sp<IRadio> radio;
};

struct Response : stubs::HidlResponse {
    Slot* slot;
    explicit Response(Slot* s) : slot(s) {}

    void onInfo(const RadioResponseInfo& info) override { done(info, {}); }
    bool done(const RadioResponseInfo& info, std::any value) {
        if (info.type == RadioResponseType::SOLICITED_ACK_EXP) slot->radio->responseAcknowledgement();
        return slot->replies.put(info.serial, static_cast<int>(info.error), std::move(value));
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
                                     const hidl_string&, const hidl_string& numeric) override {
        return ok(i, Operator{longName, numeric});
    }
    Return<void> getCurrentCallsResponse(const RadioResponseInfo& i,
                                         const hidl_vec<Call>& v) override {
        return ok(i, std::vector<Call>(v));
    }
    Return<void> dialResponse(const RadioResponseInfo& i) override { return ok(i, Done{}); }
    Return<void> acceptCallResponse(const RadioResponseInfo& i) override { return ok(i, Done{}); }
    Return<void> hangupConnectionResponse(const RadioResponseInfo& i) override {
        return ok(i, Done{});
    }
    Return<void> sendSmsResponse(const RadioResponseInfo& i, const SendSmsResult& v) override {
        return ok(i, v);
    }
    Return<void> acknowledgeLastIncomingGsmSmsResponse(const RadioResponseInfo& i) override {
        return ok(i, Done{});
    }
    Return<void> iccIOForAppResponse(const RadioResponseInfo& i, const IccIoResult& v) override {
        return ok(i, v);
    }
    Return<void> getIMSIForAppResponse(const RadioResponseInfo& i, const hidl_string& v) override {
        return ok(i, std::string(v).substr(0, 6));
    }
    Return<void> supplyIccPinForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPukForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPin2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPuk2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> changeIccPinForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> changeIccPin2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> setFacilityLockForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> getBasebandVersionResponse(const RadioResponseInfo& i,
                                            const hidl_string& v) override {
        return ok(i, std::string(v));
    }
    Return<void> getDeviceIdentityResponse(const RadioResponseInfo& i, const hidl_string& imei,
                                           const hidl_string& imeisv, const hidl_string&,
                                           const hidl_string&) override {
        return ok(i, Device{imei, imeisv});
    }
    Return<void> setupDataCallResponse(const RadioResponseInfo& i,
                                       const SetupDataCallResult& v) override {
        // Connected after we gave up waiting: not to be left connected with nobody knowing.
        if (!done(i, v) && i.error == RadioError::NONE && v.status == DataCallFailCause::NONE)
            slot->radio->deactivateDataCall(0, v.cid, false);
        return Void();
    }
    Return<void> getDataCallListResponse(const RadioResponseInfo& i,
                                         const hidl_vec<SetupDataCallResult>& v) override {
        return ok(i, std::vector<SetupDataCallResult>(v));
    }
};

struct Indication : stubs::HidlIndication {
    Slot* slot;
    const Events* events;
    int number;
    Indication(Slot* s, const Events* e, int n) : slot(s), events(e), number(n) {}
    void onType(RadioIndicationType type) override {
        if (type == RadioIndicationType::UNSOLICITED_ACK_EXP) slot->radio->responseAcknowledgement();
    }
    Return<void> simStatusChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> networkStateChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> callStateChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> newSms(RadioIndicationType type, const hidl_vec<uint8_t>& pdu) override {
        onType(type);
        events->sms(number, std::vector<uint8_t>(pdu));
        return Void();
    }
};

std::string hex(const uint8_t* from, const uint8_t* to) {
    std::string out;
    for (; from != to; ++from) {
        out += "0123456789ABCDEF"[*from >> 4];
        out += "0123456789ABCDEF"[*from & 15];
    }
    return out;
}

template <class T>
bool get(Slot& s, int32_t serial, const Return<void>& sent, T* out,
         std::chrono::seconds timeout = std::chrono::seconds(5)) {
    if (!sent.isOk()) {
        s.replies.drop(serial);
        return false;
    }
    auto r = s.replies.take(serial, timeout);
    if (!r || r->error != 0 || !std::any_cast<T>(&r->value)) return false;
    *out = std::move(*std::any_cast<T>(&r->value));
    return true;
}

class HidlRadio : public Radio {
  public:
    bool open(const Events* events) {
        for (int i = 0; i < kSims; i++) {
            auto s = std::make_unique<Slot>();
            // The first is waited for; a second may be declared by a phone that has one card.
            const std::string name = "slot" + std::to_string(i + 1);
            s->radio = i ? IRadio::tryGetService(name) : IRadio::getService(name);
            if (s->radio == nullptr) break;
            if (!s->radio->setResponseFunctions(new Response(s.get()), new Indication(s.get(), events, i))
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

    bool identity(int slot, std::string* firmware, std::string* imei, std::string* svn) override {
        Slot& s = *slots_[slot];
        int32_t n = s.replies.next();
        get(s, n, s.radio->getBasebandVersion(n), firmware);
        Device device;
        n = s.replies.next();
        get(s, n, s.radio->getDeviceIdentity(n), &device);
        *imei = device.imei;
        *svn = device.svn;
        return !firmware->empty() && !imei->empty();
    }

    bool read(int slot, SimState* out) override {
        Slot& s = *slots_[slot];
        *out = {};
        int32_t n = s.replies.next();
        CardStatus card;
        if (!get(s, n, s.radio->getIccCardStatus(n), &card)) return false;
        if (card.cardState != CardState::PRESENT) return true;
        out->present = true;
        for (const auto& a : card.applications) {
            out->apps.push_back({static_cast<uint8_t>(a.appType), static_cast<uint8_t>(a.appState),
                                 static_cast<uint8_t>(a.pin1), static_cast<uint8_t>(a.pin2),
                                 a.pin1Replaced != 0, unhex(a.aidPtr)});
        }
        out->gsmApp = card.gsmUmtsSubscriptionAppIndex;
        out->cdmaApp = card.cdmaSubscriptionAppIndex;
        out->universalPin = static_cast<uint8_t>(card.universalPinState);
        calls(s, &out->calls);

        VoiceRegStateResult voice;
        DataRegStateResult data;
        n = s.replies.next();
        const bool haveVoice = get(s, n, s.radio->getVoiceRegistrationState(n), &voice);
        n = s.replies.next();
        const bool haveData = get(s, n, s.radio->getDataRegistrationState(n), &data);
        auto in = [](RegState r) { return r == RegState::REG_HOME || r == RegState::REG_ROAMING; };
        // A card that waits for its PIN may have no network to speak of: it is still a card.
        if (!haveVoice && !haveData) return !ready(*out);
        const bool dataIn = haveData && in(data.regState), voiceIn = haveVoice && in(voice.regState);
        out->registered = dataIn || voiceIn;
        out->dataRegistered = dataIn;
        out->roaming = (haveData && data.regState == RegState::REG_ROAMING) ||
                       (haveVoice && voice.regState == RegState::REG_ROAMING);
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
            if (strength.lte.rsrp > 0 && strength.lte.rsrp < 200) out->rsrp = -strength.lte.rsrp;
            if (strength.lte.rsrq > 0 && strength.lte.rsrq < 40) out->rsrq = -strength.lte.rsrq;
            const int asu = out->rat == 14 || out->rat == 19 ? strength.lte.signalStrength
                                                             : strength.gw.signalStrength;
            if (asu >= 0 && asu <= 31) out->rssi = 2 * asu - 113;
        }
        n = s.replies.next();
        Operator op;
        if (get(s, n, s.radio->getOperator(n), &op)) {
            out->carrier = op.longName;
            parseNumeric(op.numeric, &out->mcc, &out->mnc);
        }
        return true;
    }

    bool sendSms(int slot, const std::vector<uint8_t>& pdu, uint16_t* ref) override {
        Slot& s = *slots_[slot];
        // The service centre's address (empty: the card's own), then the TPDU.
        if (pdu.empty() || 1u + pdu[0] >= pdu.size()) return false;
        const uint8_t* tpdu = pdu.data() + 1 + pdu[0];
        GsmSmsMessage m;
        if (pdu[0]) m.smscPdu = hex(pdu.data(), tpdu);
        m.pdu = hex(tpdu, pdu.data() + pdu.size());
        const int32_t n = s.replies.next();
        SendSmsResult result;
        if (!get(s, n, s.radio->sendSms(n, m), &result, std::chrono::seconds(60))) return false;
        *ref = result.messageRef;
        return true;
    }

    bool ackSms(int slot, bool stored) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n,
                   s.radio->acknowledgeLastIncomingGsmSms(
                           n, stored, SmsAcknowledgeFailCause::UNSPECIFIED_ERROR),
                   &done);
    }

    bool dial(int slot, const std::string& number, int* index) override {
        Slot& s = *slots_[slot];
        Dial d = {};
        d.address = number;
        const int32_t n = s.replies.next();
        Done done;
        if (!get(s, n, s.radio->dial(n, d), &done)) return false;
        std::vector<igsi::modem::Call> now;
        calls(s, &now);
        for (const auto& c : now)
            if (!c.incoming && (c.state == 2 || c.state == 3)) *index = c.index;
        return true;
    }

    bool answerCall(int slot) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n, s.radio->acceptCall(n), &done);
    }

    bool hangup(int slot, int index) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n, s.radio->hangup(n, index), &done);
    }

    igsi::modem::PinResult pin(int slot, const igsi::modem::PinRequest& p) override {
        using Pin = igsi::modem::PinRequest;
        Slot& s = *slots_[slot];
        const bool two = p.number == 2;
        const int32_t n = s.replies.next();
        // Sent once: without an answer it is not sent again.
        const auto sent =
                p.op == Pin::kVerify && two ? s.radio->supplyIccPin2ForApp(n, p.value, p.aid)
                : p.op == Pin::kVerify      ? s.radio->supplyIccPinForApp(n, p.value, p.aid)
                : p.op == Pin::kUnblock && two
                        ? s.radio->supplyIccPuk2ForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kUnblock ? s.radio->supplyIccPukForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kChange && two
                        ? s.radio->changeIccPin2ForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kChange
                        ? s.radio->changeIccPinForApp(n, p.value, p.newValue, p.aid)
                        // The SIM's lock or fixed dialling; for voice, data and fax.
                        : s.radio->setFacilityLockForApp(n, two ? "FD" : "SC", p.enable, p.value, 7,
                                                      p.aid);
        igsi::modem::PinResult out;
        if (!sent.isOk()) {
            s.replies.drop(n);
            return out;
        }
        // An error's answer has the tries left too.
        auto r = s.replies.take(n, std::chrono::seconds(30));
        if (!r) return out;
        out.answered = true;
        out.error = r->error;
        if (const Retries* left = std::any_cast<Retries>(&r->value)) out.retries = left->left;
        return out;
    }

    bool simIo(int slot, const igsi::modem::SimIo& io, uint8_t* sw1, uint8_t* sw2,
               std::vector<uint8_t>* data) override {
        Slot& s = *slots_[slot];
        IccIo c = {};
        c.command = io.command;
        c.fileId = io.file;
        c.path = io.path;
        c.p1 = io.p1;
        c.p2 = io.p2;
        c.p3 = io.p3;
        c.aid = io.aid;
        const int32_t n = s.replies.next();
        const auto sent = s.radio->iccIOForApp(n, c);
        if (!sent.isOk()) {
            s.replies.drop(n);
            return false;
        }
        // The card's refusal is an answer too: the status words are with it, whatever the error.
        auto r = s.replies.take(n);
        const IccIoResult* result = r ? std::any_cast<IccIoResult>(&r->value) : nullptr;
        if (!result || (!result->sw1 && !result->sw2)) return false;
        *sw1 = result->sw1;
        *sw2 = result->sw2;
        *data = unhex(result->simResponse);
        return true;
    }

    bool canData(int) const override { return true; }

    std::string plmn(int slot) override {
        Slot& s = *slots_[slot];
        int32_t n = s.replies.next();
        CardStatus card;
        std::string digits;
        if (!get(s, n, s.radio->getIccCardStatus(n), &card)) return "";
        const int app = card.gsmUmtsSubscriptionAppIndex;
        // Not ready: locked by its PIN, which is not ours to enter.
        if (app < 0 || app >= static_cast<int>(card.applications.size()) ||
            card.applications[app].appState != AppState::READY)
            return "";
        n = s.replies.next();
        get(s, n, s.radio->getImsiForApp(n, card.applications[app].aidPtr), &digits);
        return digits;
    }

    bool startData(int slot, const SimState& state, const Apn& apn, bool roaming,
                   DataCall* out) override {
        Slot& s = *slots_[slot];

        DataProfileInfo profile = {};
        profile.profileId = DataProfileId::DEFAULT;
        profile.apn = apn.apn;
        profile.protocol = apn.ipv6 ? "IPV4V6" : "IP";
        profile.authType = static_cast<ApnAuthType>(apn.auth);
        profile.user = apn.user;
        profile.password = apn.password;
        profile.type = DataProfileInfoType::THREE_GPP;
        profile.enabled = true;

        // "modemCognitive" false: the profile is not one the modem was given to keep.
        int32_t n = s.replies.next();
        s.radio->setDataAllowed(n, true);
        s.replies.take(n);
        n = s.replies.next();
        s.radio->setInitialAttachApn(n, profile, false, state.roaming);
        s.replies.take(n);

        n = s.replies.next();
        const auto sent = s.radio->setupDataCall(n, static_cast<RadioTechnology>(state.rat),
                                                 profile, false, roaming, state.roaming);
        auto r = s.replies.take(n, std::chrono::seconds(90));
        const SetupDataCallResult* call =
                r ? std::any_cast<SetupDataCallResult>(&r->value) : nullptr;
        if (!sent.isOk() || !call || r->error != 0 || call->status != DataCallFailCause::NONE) {
            ALOGW("setupDataCall: error %d, cause %d", r ? r->error : -1,
                  call ? static_cast<int>(call->status) : -1);
            return false;
        }
        DataCall c;
        c.cid = call->cid;
        c.ifname = call->ifname;
        c.mtu = call->mtu;
        if (!setAddresses(words(call->addresses), words(call->gateways), words(call->dnses), &c) ||
            c.ifname.empty()) {
            ALOGW("data call without an IPv4 address (IPv6-only is not supported)");
            stopData(slot, c.cid);
            return false;
        }
        *out = std::move(c);
        return true;
    }

    bool dataAlive(int slot, int cid) override {
        Slot& s = *slots_[slot];
        std::vector<SetupDataCallResult> calls;
        const int32_t n = s.replies.next();
        if (!get(s, n, s.radio->getDataCallList(n), &calls)) return true;  // no answer is no news
        for (const auto& c : calls) {
            if (c.cid == cid) return c.active != 0;  // 0: inactive
        }
        return false;
    }

    void stopData(int slot, int cid) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        s.radio->deactivateDataCall(n, cid, false /* not because the radio goes off */);
        s.replies.take(n);
    }

  private:
    void calls(Slot& s, std::vector<igsi::modem::Call>* out) {
        std::vector<Call> calls;
        const int32_t n = s.replies.next();
        if (!get(s, n, s.radio->getCurrentCalls(n), &calls)) return;
        for (const Call& c : calls) {
            if (!c.isVoice) continue;
            out->push_back({static_cast<uint8_t>(c.index), static_cast<uint8_t>(c.state), c.isMT,
                            c.number});
        }
    }

    std::vector<std::unique_ptr<Slot>> slots_;
};

}  // namespace

std::unique_ptr<Radio> hidlRadio(const Events* events) {
    ::android::hardware::configureRpcThreadpool(2, false /* callerWillJoin */);
    // Without this no thread takes the HAL's answers.
    ::android::hardware::ProcessState::self()->startThreadPool();
    auto r = std::make_unique<HidlRadio>();
    if (!r->open(events)) return nullptr;
    return r;
}

}  // namespace igsi::cellular
