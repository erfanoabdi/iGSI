// SPDX-License-Identifier: GPL-3.0-or-later
// The HIDL radio HAL of older vendors: IRadio 1.5 and 1.6, the oldest that the framework
// compatibility matrices still take (FCM 7). Each call is made in the newest version the HAL has,
// as Android's own telephony does.

#define LOG_TAG "igsi-cellular"

#include <android/hardware/radio/1.6/IRadio.h>
#include <hidl/HidlTransportSupport.h>
#include <hwbinder/ProcessState.h>
#include <log/log.h>
#include <unistd.h>

#include "radio.h"
#include "radio_hidl_answers.h"

namespace igsi::cellular {
namespace {

using namespace hidl;

// RadioError::REQUEST_NOT_SUPPORTED.
constexpr int kNotSupported = 6;

struct Slot {
    Replies replies;
    sp<V1_5::IRadio> radio;
    sp<V1_6::IRadio> radio16;  // null on a 1.5 HAL
    LastCalls lastCalls;
};

struct Died : android::hardware::hidl_death_recipient {
    void serviceDied(uint64_t, const android::wp<android::hidl::base::V1_0::IBase>&) override {
        ALOGE("the radio HAL died");
        _exit(1);  // init starts us again, and we find the new one
    }
};

struct Indication : stubs::HidlIndication {
    Slot* slot;
    const Events* events;
    int number;
    Indication(Slot* s, const Events* e, int n) : slot(s), events(e), number(n) {}
    void onType(V1_0::RadioIndicationType type) override {
        if (type == V1_0::RadioIndicationType::UNSOLICITED_ACK_EXP)
            slot->radio->responseAcknowledgement().isOk();
    }
    Return<void> simStatusChanged(V1_0::RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> networkStateChanged(V1_0::RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> callStateChanged(V1_0::RadioIndicationType type) override {
        onType(type);
        events->changed();
        return Void();
    }
    Return<void> newSms(V1_0::RadioIndicationType type, const hidl_vec<uint8_t>& pdu) override {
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

// A request that answers only whether.
bool did(Slot& s, int32_t serial, const Return<void>& sent) {
    if (!sent.isOk()) {
        s.replies.drop(serial);
        return false;
    }
    auto r = s.replies.take(serial);
    return r && r->error == 0;
}

class HidlRadio : public Radio {
  public:
    bool open(const Events* events) {
        died_ = new Died();
        for (int i = 0; i < kSims; i++) {
            auto s = std::make_unique<Slot>();
            // The first is waited for; a second may be declared by a phone that has one card.
            const std::string name = "slot" + std::to_string(i + 1);
            s->radio = i ? V1_5::IRadio::tryGetService(name) : V1_5::IRadio::getService(name);
            if (s->radio == nullptr) break;
            s->radio16 = V1_6::IRadio::castFrom(s->radio).withDefault(nullptr);
            s->radio->linkToDeath(died_, i).isOk();
            if (!s->radio
                         ->setResponseFunctions(new Response(&s->replies, s->radio),
                                                new Indication(s.get(), events, i))
                         .isOk()) {
                s.release();  // the HAL may hold the callbacks, and they this
                break;
            }
            ALOGI("%s: IRadio %s", name.c_str(), s->radio16 != nullptr ? "1.6" : "1.5");
            slots_.push_back(std::move(s));
        }
        return !slots_.empty();
    }

    int slots() const override { return slots_.size(); }

    bool powerOn(int slot) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        // Not for an emergency call.
        return did(s, n,
                   s.radio16 != nullptr ? s.radio16->setRadioPower_1_6(n, true, false, false)
                                        : s.radio->setRadioPower_1_5(n, true, false, false));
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
        Card card;
        if (!get(s, n, s.radio->getIccCardStatus(n), &card)) return false;
        if (card.state != V1_0::CardState::PRESENT) return true;
        out->present = true;
        for (const auto& a : card.apps) {
            out->apps.push_back({static_cast<uint8_t>(a.appType), static_cast<uint8_t>(a.appState),
                                 static_cast<uint8_t>(a.pin1), static_cast<uint8_t>(a.pin2),
                                 a.pin1Replaced != 0, unhex(a.aidPtr)});
        }
        out->gsmApp = card.gsmApp;
        out->cdmaApp = card.cdmaApp;
        out->universalPin = card.universalPin;
        calls(s, &out->calls);

        Registration voice, data;
        const bool haveVoice = registered(s, true, &voice);
        const bool haveData = registered(s, false, &data);
        // A card that waits for its PIN may have no network to speak of: it is still a card.
        if (!haveVoice && !haveData) return !ready(*out);
        using V1_0::RegState;
        auto in = [](RegState r) { return r == RegState::REG_HOME || r == RegState::REG_ROAMING; };
        const bool dataIn = haveData && in(data.state), voiceIn = haveVoice && in(voice.state);
        out->registered = dataIn || voiceIn;
        out->dataRegistered = dataIn;
        out->roaming = (haveData && data.state == RegState::REG_ROAMING) ||
                       (haveVoice && voice.state == RegState::REG_ROAMING);
        out->rat = dataIn ? data.rat : voiceIn ? voice.rat : 0;
        if (!out->registered) return true;

        Readings strength;
        n = s.replies.next();
        if (get(s, n,
                s.radio16 != nullptr ? s.radio16->getSignalStrength_1_6(n)
                                     : s.radio->getSignalStrength_1_4(n),
                &strength)) {
            out->bars = bars(out->rat, strength.signal);
            strengths(out->rat, strength, &out->rssi, &out->rsrp, &out->rsrq);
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
        V1_0::GsmSmsMessage m;
        if (pdu[0]) m.smscPdu = hex(pdu.data(), tpdu);
        m.pdu = hex(tpdu, pdu.data() + pdu.size());
        const int32_t n = s.replies.next();
        V1_0::SendSmsResult result;
        if (!get(s, n,
                 s.radio16 != nullptr ? s.radio16->sendSms_1_6(n, m) : s.radio->sendSms(n, m),
                 &result, std::chrono::seconds(60)))
            return false;
        *ref = result.messageRef;
        return true;
    }

    bool ackSms(int slot, bool stored) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        return did(s, n,
                   s.radio->acknowledgeLastIncomingGsmSms(
                           n, stored, V1_0::SmsAcknowledgeFailCause::UNSPECIFIED_ERROR));
    }

    bool dial(int slot, const std::string& number, int* index) override {
        Slot& s = *slots_[slot];
        V1_0::Dial d = {};
        d.address = number;
        const int32_t n = s.replies.next();
        if (!did(s, n, s.radio->dial(n, d))) return false;
        Calls now;
        calls(s, &now);
        for (const auto& c : now)
            if (!c.incoming && (c.state == 2 || c.state == 3)) *index = c.index;
        return true;
    }

    bool answerCall(int slot) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        return did(s, n, s.radio->acceptCall(n));
    }

    bool hangup(int slot, int index) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        return did(s, n, s.radio->hangup(n, index));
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

    bool setMute(int slot, bool muted) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        return did(s, n, s.radio->setMute(n, muted));
    }

    bool simIo(int slot, const igsi::modem::SimIo& io, uint8_t* sw1, uint8_t* sw2,
               std::vector<uint8_t>* data) override {
        Slot& s = *slots_[slot];
        V1_0::IccIo c = {};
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
        const auto* result = r ? std::any_cast<V1_0::IccIoResult>(&r->value) : nullptr;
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
        Card card;
        std::string digits;
        if (!get(s, n, s.radio->getIccCardStatus(n), &card)) return "";
        const int app = card.gsmApp;
        // Not ready: locked by its PIN, which is not ours to enter.
        if (app < 0 || app >= static_cast<int>(card.apps.size()) ||
            card.apps[app].appState != V1_0::AppState::READY)
            return "";
        n = s.replies.next();
        get(s, n, s.radio->getImsiForApp(n, card.apps[app].aidPtr), &digits);
        return digits;
    }

    bool startData(int slot, const SimState& state, const Apn& apn, bool roaming,
                   DataCall* out) override {
        Slot& s = *slots_[slot];

        V1_5::DataProfileInfo profile = {};
        profile.profileId = V1_0::DataProfileId::INVALID;  // none the modem keeps
        profile.apn = apn.apn;
        profile.protocol = profile.roamingProtocol =
                apn.ipv6 ? V1_4::PdpProtocolType::IPV4V6 : V1_4::PdpProtocolType::IP;
        profile.authType = static_cast<V1_0::ApnAuthType>(apn.auth);
        profile.user = apn.user;
        profile.password = apn.password;
        profile.type = V1_0::DataProfileInfoType::THREE_GPP;
        profile.enabled = true;
        profile.supportedApnTypesBitmap = static_cast<int>(V1_0::ApnTypes::DEFAULT);
        profile.preferred = true;
        profile.persistent = false;  // the modem is not to connect by itself later

        int32_t n = s.replies.next();
        did(s, n, s.radio->setDataAllowed(n, true));
        n = s.replies.next();
        did(s, n, s.radio->setInitialAttachApn_1_5(n, profile));

        const auto network = static_cast<V1_5::AccessNetwork>(accessNetwork(state.rat));
        const auto reason = V1_2::DataRequestReason::NORMAL;
        n = s.replies.next();
        // In 1.6: no PDU session id, slice or traffic descriptor of ours; any rule may match.
        DataCallResult call;
        const auto sent =
                s.radio16 != nullptr
                        ? s.radio16->setupDataCall_1_6(n, network, profile, roaming, reason, {},
                                                       {}, 0, {}, {}, true)
                        : s.radio->setupDataCall_1_5(n, network, profile, roaming, reason, {}, {});
        if (!get(s, n, sent, &call, std::chrono::seconds(90)) || call.cause != 0) {
            ALOGW("setupDataCall: cause %d", call.cause);
            return false;
        }
        DataCall c;
        c.cid = call.cid;
        c.ifname = call.ifname;
        c.mtu = call.mtu;
        if (!setAddresses(call.addresses, call.gateways, call.dnses, &c) || c.ifname.empty()) {
            ALOGW("data call without an IPv4 address (IPv6-only is not supported)");
            stopData(slot, c.cid);
            return false;
        }
        *out = std::move(c);
        return true;
    }

    bool dataAlive(int slot, int cid) override {
        Slot& s = *slots_[slot];
        std::vector<DataCallResult> list;
        const int32_t n = s.replies.next();
        if (!get(s, n,
                 s.radio16 != nullptr ? s.radio16->getDataCallList_1_6(n)
                                      : s.radio->getDataCallList(n),
                 &list))
            return true;  // no answer is no news
        for (const auto& c : list) {
            if (c.cid == cid) return c.active != 0;  // 0: inactive
        }
        return false;
    }

    void stopData(int slot, int cid) override {
        Slot& s = *slots_[slot];
        const int32_t n = s.replies.next();
        did(s, n, s.radio->deactivateDataCall_1_2(n, cid, V1_2::DataRequestReason::NORMAL));
    }

  private:
    void calls(Slot& s, Calls* out) {
        const int32_t n = s.replies.next();
        if (!get(s, n,
                 s.radio16 != nullptr ? s.radio16->getCurrentCalls_1_6(n)
                                      : s.radio->getCurrentCalls(n),
                 out)) {
            *out = s.lastCalls.missed();
            return;
        }
        s.lastCalls.listed(*out);
    }

    // A 1.6 HAL may not have the 1.6 request: then the 1.5 one, as RIL.java falls back.
    bool registered(Slot& s, bool voice, Registration* out) {
        if (s.radio16 != nullptr) {
            const int32_t n = s.replies.next();
            const auto sent = voice ? s.radio16->getVoiceRegistrationState_1_6(n)
                                    : s.radio16->getDataRegistrationState_1_6(n);
            if (!sent.isOk()) {
                s.replies.drop(n);
                return false;
            }
            auto r = s.replies.take(n);
            if (!r || r->error != kNotSupported) {
                if (!r || r->error != 0 || !std::any_cast<Registration>(&r->value)) return false;
                *out = *std::any_cast<Registration>(&r->value);
                return true;
            }
        }
        const int32_t n = s.replies.next();
        return get(s, n,
                   voice ? s.radio->getVoiceRegistrationState_1_5(n)
                         : s.radio->getDataRegistrationState_1_5(n),
                   out);
    }

    std::vector<std::unique_ptr<Slot>> slots_;
    sp<Died> died_;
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
