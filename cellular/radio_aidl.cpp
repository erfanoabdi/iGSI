// SPDX-License-Identifier: GPL-3.0-or-later

#define LOG_TAG "igsi-cellular"

#include <aidl/android/hardware/radio/data/ApnTypes.h>
#include <aidl/android/hardware/radio/data/IRadioData.h>
#include <aidl/android/hardware/radio/modem/IRadioModem.h>
#include <aidl/android/hardware/radio/network/IRadioNetwork.h>
#include <aidl/android/hardware/radio/sim/IRadioSim.h>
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
using radio::modem::ImeiInfo;
using radio::modem::IRadioModem;
using radio::network::IRadioNetwork;
using radio::network::RegState;
using radio::network::RegStateResult;
using radio::network::SignalStrength;
using radio::sim::AppStatus;
using radio::sim::CardStatus;
using radio::sim::IRadioSim;
using ::ndk::ScopedAStatus;

struct Operator {
    std::string longName;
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
    void onType(RadioIndicationType type) override {
        if (type == RadioIndicationType::UNSOLICITED_ACK_EXP) service->responseAcknowledgement();
    }
};

struct SimResponse : Response<stubs::SimResponse, IRadioSim> {
    ScopedAStatus getIccCardStatusResponse(const RadioResponseInfo& i, const CardStatus& v) override {
        return ok(i, v);
    }
    ScopedAStatus getImsiForAppResponse(const RadioResponseInfo& i, const std::string& v) override {
        return ok(i, v.substr(0, 6));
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
                                      const std::string&, const std::string&) override {
        return ok(i, Operator{longName});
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
};

template <class R, class I, class Service>
bool listen(const std::shared_ptr<Service>& s, Replies* replies) {
    auto response = ::ndk::SharedRefBase::make<R>();
    response->replies = replies;
    response->service = s;
    auto indication = ::ndk::SharedRefBase::make<I>();
    indication->service = s;
    return s->setResponseFunctions(response, indication).isOk();
}

// The value of an answer without error.
template <class T>
bool get(Slot& s, int32_t serial, const ScopedAStatus& sent, T* out) {
    if (!sent.isOk()) {
        s.replies.drop(serial);
        return false;
    }
    auto r = s.replies.take(serial);
    if (!r || r->error != 0 || !std::any_cast<T>(&r->value)) return false;
    *out = std::move(*std::any_cast<T>(&r->value));
    return true;
}

class AidlRadio : public Radio {
  public:
    bool open() {
        for (int i = 0; i < kSims; i++) {
            auto s = std::make_unique<Slot>();
            s->sim = service<IRadioSim>(i);
            s->network = service<IRadioNetwork>(i);
            s->modem = service<IRadioModem>(i);
            s->data = service<IRadioData>(i);
            if (!s->sim || !s->network || !s->modem) break;
            if (!listen<SimResponse, Indication<stubs::SimIndication, IRadioSim>>(s->sim, &s->replies) ||
                !listen<NetworkResponse, Indication<stubs::NetworkIndication, IRadioNetwork>>(
                        s->network, &s->replies) ||
                !listen<ModemResponse, Indication<stubs::ModemIndication, IRadioModem>>(
                        s->modem, &s->replies)) {
                s.release();  // the HAL may hold the callbacks, and they this
                break;
            }
            if (s->data && !listen<DataResponse, Indication<stubs::DataIndication, IRadioData>>(
                                   s->data, &s->replies))
                s->data = nullptr;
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

        RegStateResult voice, data;
        n = s.replies.next();
        const bool haveVoice = get(s, n, s.network->getVoiceRegistrationState(n), &voice);
        n = s.replies.next();
        const bool haveData = get(s, n, s.network->getDataRegistrationState(n), &data);
        if (!haveVoice && !haveData) return false;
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
        }
        Operator op;
        n = s.replies.next();
        if (get(s, n, s.network->getOperator(n), &op)) out->carrier = op.longName;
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
    bool list(Slot& s, std::vector<SetupDataCallResult>* out) {
        const int32_t n = s.replies.next();
        return get(s, n, s.data->getDataCallList(n), out);
    }

    std::vector<std::unique_ptr<Slot>> slots_;
};

}  // namespace

std::unique_ptr<Radio> aidlRadio() {
    auto r = std::make_unique<AidlRadio>();
    if (!r->open()) return nullptr;
    return r;
}

}  // namespace igsi::cellular
