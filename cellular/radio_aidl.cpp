// SPDX-License-Identifier: GPL-3.0-or-later

#define LOG_TAG "igsi-cellular"

#include <aidl/android/hardware/radio/data/ApnTypes.h>
#include <aidl/android/hardware/radio/data/IRadioData.h>
#include <aidl/android/hardware/radio/messaging/IRadioMessaging.h>
#include <aidl/android/hardware/radio/modem/IRadioModem.h>
#include <aidl/android/hardware/radio/network/IRadioNetwork.h>
#include <aidl/android/hardware/radio/sim/IRadioSim.h>
#include <aidl/android/hardware/radio/voice/IRadioVoice.h>
#include <android/binder_manager.h>
#include <log/log.h>
#include <stdio.h>

#include "radio.h"
#include "stubs_aidl.h"

namespace igsi::cellular {
namespace {

namespace radio = ::aidl::android::hardware::radio;
using radio::AccessNetwork;
using radio::RadioError;
using radio::RadioIndicationType;
using radio::RadioResponseInfo;
using radio::RadioResponseType;
using radio::RadioTechnology;
using radio::data::DataProfileInfo;
using radio::data::DataRequestReason;
using radio::data::IRadioData;
using radio::data::PdpProtocolType;
using radio::data::SetupDataCallResult;
using radio::messaging::GsmSmsMessage;
using radio::messaging::IRadioMessaging;
using radio::messaging::SendSmsResult;
using radio::messaging::SmsAcknowledgeFailCause;
using HalCall = radio::voice::Call;
using radio::voice::Dial;
using radio::voice::IRadioVoice;
using radio::modem::ImeiInfo;
using radio::modem::IRadioModem;
using radio::network::IRadioNetwork;
using radio::network::RegState;
using radio::network::RegStateResult;
using radio::network::SignalStrength;
using radio::sim::AppStatus;
using radio::sim::CardStatus;
using radio::sim::IccIo;
using radio::sim::IccIoResult;
using radio::sim::IRadioSim;
using ::ndk::ScopedAStatus;

struct Operator {
    std::string longName, numeric;
};

// An answer that says only whether.
struct Done {};

struct Retries {
    int32_t left;
};

// A callback object of the HAL: answers go to `replies`, and what asks for it is acknowledged,
// which lets the RIL drop its wake lock.
template <class Stub, class Service>
struct Response : Stub {
    Replies* replies = nullptr;
    std::shared_ptr<Service> service;

    void onInfo(const RadioResponseInfo& info) override { done(info, {}); }
    bool done(const RadioResponseInfo& info, std::any value) {
        if (info.type == RadioResponseType::SOLICITED_ACK_EXP) service->responseAcknowledgement();
        return replies->put(info.serial, static_cast<int>(info.error), std::move(value));
    }
    ScopedAStatus ok(const RadioResponseInfo& info, std::any value) {
        done(info, std::move(value));
        return ScopedAStatus::ok();
    }
};

template <class Stub, class Service>
struct Indication : Stub {
    std::shared_ptr<Service> service;
    const Events* events = nullptr;
    int slot = 0;
    void onType(RadioIndicationType type) override {
        if (type == RadioIndicationType::UNSOLICITED_ACK_EXP) service->responseAcknowledgement();
    }
};

struct SimResponse : Response<stubs::SimResponse, IRadioSim> {
    ScopedAStatus getIccCardStatusResponse(const RadioResponseInfo& i, const CardStatus& v) override {
        return ok(i, v);
    }
    ScopedAStatus iccIoForAppResponse(const RadioResponseInfo& i, const IccIoResult& v) override {
        return ok(i, v);
    }
    ScopedAStatus getImsiForAppResponse(const RadioResponseInfo& i, const std::string& v) override {
        return ok(i, v.substr(0, 6));
    }
    ScopedAStatus supplyIccPinForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus supplyIccPukForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus supplyIccPin2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus supplyIccPuk2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus changeIccPinForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus changeIccPin2ForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    ScopedAStatus setFacilityLockForAppResponse(const RadioResponseInfo& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
};

struct NetworkResponse : Response<stubs::NetworkResponse, IRadioNetwork> {
    ScopedAStatus getSignalStrengthResponse(const RadioResponseInfo& i,
                                            const SignalStrength& v) override {
        return ok(i, v);
    }
    ScopedAStatus getVoiceRegistrationStateResponse(const RadioResponseInfo& i,
                                                    const RegStateResult& v) override {
        return ok(i, v);
    }
    ScopedAStatus getDataRegistrationStateResponse(const RadioResponseInfo& i,
                                                   const RegStateResult& v) override {
        return ok(i, v);
    }
    ScopedAStatus getOperatorResponse(const RadioResponseInfo& i, const std::string& longName,
                                                                             const std::string&, const std::string& numeric) override {
        return ok(i, Operator{longName, numeric});
    }
};

struct VoiceResponse : Response<stubs::VoiceResponse, IRadioVoice> {
    ScopedAStatus getCurrentCallsResponse(const RadioResponseInfo& i,
                                          const std::vector<HalCall>& v) override {
        return ok(i, v);
    }
    ScopedAStatus dialResponse(const RadioResponseInfo& i) override { return ok(i, Done{}); }
    ScopedAStatus acceptCallResponse(const RadioResponseInfo& i) override { return ok(i, Done{}); }
    ScopedAStatus hangupConnectionResponse(const RadioResponseInfo& i) override {
        return ok(i, Done{});
    }
};

struct MessagingResponse : Response<stubs::MessagingResponse, IRadioMessaging> {
    ScopedAStatus sendSmsResponse(const RadioResponseInfo& i, const SendSmsResult& v) override {
        return ok(i, v);
    }
    ScopedAStatus acknowledgeLastIncomingGsmSmsResponse(const RadioResponseInfo& i) override {
        return ok(i, Done{});
    }
};

struct SimIndication : Indication<stubs::SimIndication, IRadioSim> {
    ScopedAStatus simStatusChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return ScopedAStatus::ok();
    }
};

struct NetworkIndication : Indication<stubs::NetworkIndication, IRadioNetwork> {
    ScopedAStatus networkStateChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return ScopedAStatus::ok();
    }
};

struct VoiceIndication : Indication<stubs::VoiceIndication, IRadioVoice> {
    ScopedAStatus callStateChanged(RadioIndicationType type) override {
        onType(type);
        events->changed();
        return ScopedAStatus::ok();
    }
};

struct MessagingIndication : Indication<stubs::MessagingIndication, IRadioMessaging> {
    ScopedAStatus newSms(RadioIndicationType type, const std::vector<uint8_t>& pdu) override {
        onType(type);
        events->sms(slot, pdu);
        return ScopedAStatus::ok();
    }
};

// getDeviceIdentity's, for the HALs before getImei.
struct Device {
    std::string imei, svn;
};

struct ModemResponse : Response<stubs::ModemResponse, IRadioModem> {
    ScopedAStatus getBasebandVersionResponse(const RadioResponseInfo& i,
                                             const std::string& v) override {
        return ok(i, v);
    }
    ScopedAStatus getImeiResponse(const RadioResponseInfo& i,
                                  const std::optional<ImeiInfo>& v) override {
        return ok(i, v ? Device{v->imei, v->svn} : Device{});
    }
    ScopedAStatus getDeviceIdentityResponse(const RadioResponseInfo& i, const std::string& imei,
                                            const std::string& imeisv, const std::string&,
                                            const std::string&) override {
        return ok(i, Device{imei, imeisv});
    }
};

struct DataResponse : Response<stubs::DataResponse, IRadioData> {
    ScopedAStatus setupDataCallResponse(const RadioResponseInfo& i,
                                        const SetupDataCallResult& v) override {
        // Connected after we gave up waiting: not to be left connected with nobody knowing.
        if (!done(i, v) && i.error == RadioError::NONE)
            service->deactivateDataCall(0, v.cid, DataRequestReason::NORMAL);
        return ScopedAStatus::ok();
    }
    ScopedAStatus getDataCallListResponse(const RadioResponseInfo& i,
                                          const std::vector<SetupDataCallResult>& v) override {
        return ok(i, v);
    }
};

template <class T>
std::shared_ptr<T> service(int slot) {
    const std::string name = std::string(T::descriptor) + "/slot" + std::to_string(slot + 1);
    if (!AServiceManager_isDeclared(name.c_str())) return nullptr;
    // The first is waited for; a second may be declared by a phone that has one card.
    return T::fromBinder(::ndk::SpAIBinder(slot ? AServiceManager_checkService(name.c_str())
                                                : AServiceManager_waitForService(name.c_str())));
}

struct Slot {
    Replies replies;
    std::shared_ptr<IRadioSim> sim;
    std::shared_ptr<IRadioNetwork> network;
    std::shared_ptr<IRadioModem> modem;
    std::shared_ptr<IRadioData> data;
    std::shared_ptr<IRadioVoice> voice;
    std::shared_ptr<IRadioMessaging> messaging;
};

template <class R, class I, class Service>
bool listen(const std::shared_ptr<Service>& s, Replies* replies, const Events* events = nullptr,
            int slot = 0) {
    auto response = ::ndk::SharedRefBase::make<R>();
    response->replies = replies;
    response->service = s;
    auto indication = ::ndk::SharedRefBase::make<I>();
    indication->service = s;
    indication->events = events;
    indication->slot = slot;
    return s->setResponseFunctions(response, indication).isOk();
}

template <class It>
std::string hex(It from, It to) {
    std::string out;
    for (; from != to; ++from) {
        out += "0123456789ABCDEF"[*from >> 4];
        out += "0123456789ABCDEF"[*from & 15];
    }
    return out;
}

// The value of an answer without error.
template <class T>
bool get(Slot& s, int32_t serial, const ScopedAStatus& sent, T* out,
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

class AidlRadio : public Radio {
  public:
    bool open(const Events* events) {
        for (int i = 0; i < kSims; i++) {
            auto s = std::make_unique<Slot>();
            s->sim = service<IRadioSim>(i);
            s->network = service<IRadioNetwork>(i);
            s->modem = service<IRadioModem>(i);
            s->data = service<IRadioData>(i);
            s->voice = service<IRadioVoice>(i);
            s->messaging = service<IRadioMessaging>(i);
            if (!s->sim || !s->network || !s->modem) break;
            if (!listen<SimResponse, SimIndication>(s->sim, &s->replies, events, i) ||
                !listen<NetworkResponse, NetworkIndication>(s->network, &s->replies, events, i) ||
                !listen<ModemResponse, Indication<stubs::ModemIndication, IRadioModem>>(
                        s->modem, &s->replies)) {
                s.release();  // the HAL may hold the callbacks, and they this
                break;
            }
            if (s->data && !listen<DataResponse, Indication<stubs::DataIndication, IRadioData>>(
                                   s->data, &s->replies))
                s->data = nullptr;
            // Without them there are no calls or messages, and the rest goes on.
            if (s->voice &&
                !listen<VoiceResponse, VoiceIndication>(s->voice, &s->replies, events, i))
                s->voice = nullptr;
            if (s->messaging && !listen<MessagingResponse, MessagingIndication>(
                                        s->messaging, &s->replies, events, i))
                s->messaging = nullptr;
            slots_.push_back(std::move(s));
        }
        return !slots_.empty();
    }

    int slots() const override { return slots_.size(); }

    bool powerOn(int slot) override {
        Slot& s = *slots_[slot];
        const int32_t serial = s.replies.next();
        const auto sent = s.modem->setRadioPower(serial, true, false, false);
        auto r = s.replies.take(serial);
        return sent.isOk() && r && r->error == 0;
    }

    bool identity(int slot, std::string* firmware, std::string* imei, std::string* svn) override {
        Slot& s = *slots_[slot];
        int32_t n = s.replies.next();
        get(s, n, s.modem->getBasebandVersion(n), firmware);
        Device device;
        n = s.replies.next();
        if (!get(s, n, s.modem->getImei(n), &device)) {
            n = s.replies.next();
            get(s, n, s.modem->getDeviceIdentity(n), &device);
        }
        *imei = device.imei;
        *svn = device.svn;
        return !firmware->empty() && !imei->empty();
    }

    bool read(int slot, SimState* out) override {
        Slot& s = *slots_[slot];
        *out = {};
        int32_t n = s.replies.next();
        CardStatus card;
        if (!get(s, n, s.sim->getIccCardStatus(n), &card)) return false;
        if (card.cardState != CardStatus::STATE_PRESENT) return true;
        out->present = true;
        for (const auto& a : card.applications) {
            out->apps.push_back({static_cast<uint8_t>(a.appType), static_cast<uint8_t>(a.appState),
                                 static_cast<uint8_t>(a.pin1), static_cast<uint8_t>(a.pin2),
                                 a.pin1Replaced, unhex(a.aidPtr)});
        }
        out->gsmApp = card.gsmUmtsSubscriptionAppIndex;
        out->cdmaApp = card.cdmaSubscriptionAppIndex;
        out->universalPin = static_cast<uint8_t>(card.universalPinState);
        if (s.voice) calls(s, &out->calls);

        RegStateResult voice, data;
        n = s.replies.next();
        const bool haveVoice = get(s, n, s.network->getVoiceRegistrationState(n), &voice);
        n = s.replies.next();
        const bool haveData = get(s, n, s.network->getDataRegistrationState(n), &data);
        // A card that waits for its PIN may have no network to speak of: it is still a card.
        if (!haveVoice && !haveData) return !ready(*out);
        auto in = [](const RegStateResult& r) {
            return r.regState == RegState::REG_HOME || r.regState == RegState::REG_ROAMING;
        };
        const bool dataIn = haveData && in(data), voiceIn = haveVoice && in(voice);
        out->registered = dataIn || voiceIn;
        out->dataRegistered = dataIn;
        out->roaming = (haveData && data.regState == RegState::REG_ROAMING) ||
                       (haveVoice && voice.regState == RegState::REG_ROAMING);
        out->rat = static_cast<int>(dataIn ? data.rat : voiceIn ? voice.rat : RadioTechnology::UNKNOWN);
        if (!out->registered) return true;

        SignalStrength strength;
        n = s.replies.next();
        if (get(s, n, s.network->getSignalStrength(n), &strength)) {
            Signal v;
            v.gsm = strength.gsm.signalStrength;
            v.wcdma = strength.wcdma.rscp;
            v.tdscdma = strength.tdscdma.rscp;
            v.lte = strength.lte.rsrp;
            v.nr = strength.nr.ssRsrp;
            out->bars = bars(out->rat, v);
            const bool nr = v.nr > 0 && v.nr < 200 && out->rat == 20;
            const int rsrp = nr ? v.nr : v.lte;
            if (rsrp > 0 && rsrp < 200) out->rsrp = -rsrp;
            if (strength.lte.rsrq > 0 && strength.lte.rsrq < 40) out->rsrq = -strength.lte.rsrq;
            const int asu = out->rat == 14 || out->rat == 19 ? strength.lte.signalStrength
                            : out->rat == 1 || out->rat == 2 || out->rat == 16
                                    ? strength.gsm.signalStrength
                                    : strength.wcdma.signalStrength;
            if (asu >= 0 && asu <= 31) out->rssi = 2 * asu - 113;
        }
        Operator op;
        n = s.replies.next();
        if (get(s, n, s.network->getOperator(n), &op)) {
            out->carrier = op.longName;
            parseNumeric(op.numeric, &out->mcc, &out->mnc);
        }
        return true;
    }

    bool sendSms(int slot, const std::vector<uint8_t>& pdu, uint16_t* ref) override {
        Slot& s = *slots_[slot];
        // The service centre's address (empty: the card's own), then the TPDU.
        if (!s.messaging || pdu.empty() || 1u + pdu[0] >= pdu.size()) return false;
        const auto tpdu = pdu.begin() + 1 + pdu[0];
        GsmSmsMessage m;
        if (pdu[0]) m.smscPdu = hex(pdu.begin(), tpdu);
        m.pdu = hex(tpdu, pdu.end());
        const int32_t n = s.replies.next();
        SendSmsResult result;
        if (!get(s, n, s.messaging->sendSms(n, m), &result, std::chrono::seconds(60))) return false;
        *ref = result.messageRef;
        return true;
    }

    bool ackSms(int slot, bool stored) override {
        Slot& s = *slots_[slot];
        if (!s.messaging) return false;
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n,
                   s.messaging->acknowledgeLastIncomingGsmSms(
                           n, stored, SmsAcknowledgeFailCause::UNSPECIFIED_ERROR),
                   &done);
    }

    bool dial(int slot, const std::string& number, int* index) override {
        Slot& s = *slots_[slot];
        if (!s.voice) return false;
        Dial d;
        d.address = number;
        int32_t n = s.replies.next();
        Done done;
        if (!get(s, n, s.voice->dial(n, d), &done)) return false;
        std::vector<igsi::modem::Call> now;
        calls(s, &now);
        for (const auto& c : now)
            if (!c.incoming && (c.state == 2 || c.state == 3)) *index = c.index;
        return true;
    }

    bool answerCall(int slot) override {
        Slot& s = *slots_[slot];
        if (!s.voice) return false;
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n, s.voice->acceptCall(n), &done);
    }

    bool hangup(int slot, int index) override {
        Slot& s = *slots_[slot];
        if (!s.voice) return false;
        const int32_t n = s.replies.next();
        Done done;
        return get(s, n, s.voice->hangup(n, index), &done);
    }

    igsi::modem::PinResult pin(int slot, const igsi::modem::PinRequest& p) override {
        using Pin = igsi::modem::PinRequest;
        Slot& s = *slots_[slot];
        const bool two = p.number == 2;
        const int32_t n = s.replies.next();
        // Sent once: without an answer it is not sent again.
        const auto sent =
                p.op == Pin::kVerify && two ? s.sim->supplyIccPin2ForApp(n, p.value, p.aid)
                : p.op == Pin::kVerify      ? s.sim->supplyIccPinForApp(n, p.value, p.aid)
                : p.op == Pin::kUnblock && two
                        ? s.sim->supplyIccPuk2ForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kUnblock ? s.sim->supplyIccPukForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kChange && two
                        ? s.sim->changeIccPin2ForApp(n, p.value, p.newValue, p.aid)
                : p.op == Pin::kChange
                        ? s.sim->changeIccPinForApp(n, p.value, p.newValue, p.aid)
                        // The SIM's lock or fixed dialling; for voice, data and fax.
                        : s.sim->setFacilityLockForApp(n, two ? "FD" : "SC", p.enable, p.value, 7,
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
        IccIo c;
        c.command = io.command;
        c.fileId = io.file;
        c.path = io.path;
        c.p1 = io.p1;
        c.p2 = io.p2;
        c.p3 = io.p3;
        c.aid = io.aid;
        const int32_t n = s.replies.next();
        const auto sent = s.sim->iccIoForApp(n, c);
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

    bool canData(int slot) const override { return slots_[slot]->data != nullptr; }

    std::string plmn(int slot) override {
        Slot& s = *slots_[slot];
        int32_t n = s.replies.next();
        CardStatus card;
        std::string digits;
        if (!get(s, n, s.sim->getIccCardStatus(n), &card)) return "";
        const int app = card.gsmUmtsSubscriptionAppIndex;
        // Not ready: locked by its PIN, which is not ours to enter.
        if (app < 0 || app >= static_cast<int>(card.applications.size()) ||
            card.applications[app].appState != AppStatus::APP_STATE_READY)
            return "";
        n = s.replies.next();
        get(s, n, s.sim->getImsiForApp(n, card.applications[app].aidPtr), &digits);
        return digits;
    }

    bool startData(int slot, const SimState& state, const Apn& apn, bool roaming,
                   DataCall* out) override {
        Slot& s = *slots_[slot];
        if (!s.data) return false;

        DataProfileInfo profile;
        profile.apn = apn.apn;
        profile.protocol = profile.roamingProtocol =
                apn.ipv6 ? PdpProtocolType::IPV4V6 : PdpProtocolType::IP;
        profile.authType = static_cast<radio::data::ApnAuthType>(apn.auth);
        profile.user = apn.user;
        profile.password = apn.password;
        profile.type = DataProfileInfo::TYPE_3GPP;
        profile.enabled = true;
        profile.supportedApnTypesBitmap = static_cast<int>(radio::data::ApnTypes::DEFAULT);
        profile.preferred = true;
        profile.persistent = false;  // the modem is not to connect by itself later
        profile.infrastructureBitmap = DataProfileInfo::INFRASTRUCTURE_CELLULAR;  // no satellites

        int32_t n = s.replies.next();
        s.data->setDataAllowed(n, true);
        s.replies.take(n);
        n = s.replies.next();
        s.data->setInitialAttachApn(n, profile);
        s.replies.take(n);

        const AccessNetwork network = state.rat == 20 ? AccessNetwork::NGRAN
                : state.rat == 14 || state.rat == 19  ? AccessNetwork::EUTRAN
                : state.rat == 1 || state.rat == 2 || state.rat == 16 ? AccessNetwork::GERAN
                                                                      : AccessNetwork::UTRAN;
        n = s.replies.next();
        const auto sent = s.data->setupDataCall(n, network, profile, roaming,
                                                DataRequestReason::NORMAL, {}, {}, 0,
                                                std::nullopt, true);
        auto r = s.replies.take(n, std::chrono::seconds(90));
        const SetupDataCallResult* call =
                r ? std::any_cast<SetupDataCallResult>(&r->value) : nullptr;
        if (!sent.isOk() || !call || r->error != 0 || static_cast<int>(call->cause) != 0) {
            ALOGW("setupDataCall: error %d, cause %d", r ? r->error : -1,
                  call ? static_cast<int>(call->cause) : -1);
            return false;
        }
        DataCall c;
        c.cid = call->cid;
        c.ifname = call->ifname;
        c.mtu = call->mtuV4;
        std::vector<std::string> addresses;
        for (const auto& a : call->addresses) addresses.push_back(a.address);
        if (!setAddresses(addresses, call->gateways, call->dnses, &c) || c.ifname.empty()) {
            ALOGW("data call without an IPv4 address (IPv6-only is not supported)");
            stopData(slot, c.cid);
            return false;
        }
        *out = std::move(c);
        return true;
    }

    bool dataAlive(int slot, int cid) override {
        std::vector<SetupDataCallResult> calls;
        if (!list(*slots_[slot], &calls)) return true;  // no answer is no news
        for (const auto& c : calls) {
            if (c.cid == cid) return c.active != SetupDataCallResult::DATA_CONNECTION_STATUS_INACTIVE;
        }
        return false;
    }

    void stopData(int slot, int cid) override {
        Slot& s = *slots_[slot];
        if (!s.data) return;
        const int32_t n = s.replies.next();
        s.data->deactivateDataCall(n, cid, DataRequestReason::NORMAL);
        s.replies.take(n);
    }

  private:
    void calls(Slot& s, std::vector<igsi::modem::Call>* out) {
        std::vector<HalCall> calls;
        const int32_t n = s.replies.next();
        if (!get(s, n, s.voice->getCurrentCalls(n), &calls)) return;
        for (const HalCall& c : calls) {
            if (!c.isVoice) continue;
            out->push_back({static_cast<uint8_t>(c.index), static_cast<uint8_t>(c.state), c.isMT,
                            c.number});
        }
    }

    bool list(Slot& s, std::vector<SetupDataCallResult>* out) {
        const int32_t n = s.replies.next();
        return get(s, n, s.data->getDataCallList(n), out);
    }

    std::vector<std::unique_ptr<Slot>> slots_;
};

}  // namespace

std::unique_ptr<Radio> aidlRadio(const Events* events) {
    auto r = std::make_unique<AidlRadio>();
    if (!r->open(events)) return nullptr;
    return r;
}

}  // namespace igsi::cellular
