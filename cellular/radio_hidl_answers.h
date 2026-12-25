// SPDX-License-Identifier: GPL-3.0-or-later
// What the HIDL IRadio 1.5 and 1.6 answer, in one form whichever version answered: the callback
// object radio_hidl.cpp gives the HAL (radio_hidl_test.cpp).
//
// The HAL answers a request in the version of the request, or for those of 1.0 in any up to its
// own.
#pragma once

#include <android/hardware/radio/1.5/IRadio.h>

#include "radio.h"
#include "stubs_hidl.h"

namespace igsi::cellular::hidl {

using ::android::sp;
using ::android::hardware::hidl_string;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;
namespace V1_0 = ::android::hardware::radio::V1_0;
namespace V1_2 = ::android::hardware::radio::V1_2;
namespace V1_4 = ::android::hardware::radio::V1_4;
namespace V1_5 = ::android::hardware::radio::V1_5;
namespace V1_6 = ::android::hardware::radio::V1_6;
using Info = V1_0::RadioResponseInfo;
using Info16 = V1_6::RadioResponseInfo;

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

struct Card {
    V1_0::CardState state{};
    int gsmApp = -1, cdmaApp = -1;
    uint8_t universalPin = 0;
    std::vector<V1_0::AppStatus> apps;
};

struct Registration {
    V1_0::RegState state{};
    int rat = 0;
};

struct DataCallResult {
    int cause = 0, cid = -1, active = 0, mtu = 0;
    std::string ifname;
    std::vector<std::string> addresses, gateways, dnses;
};

using Calls = std::vector<igsi::modem::Call>;

inline void add(Calls* out, const V1_0::Call& c) {
    if (!c.isVoice) return;
    out->push_back({static_cast<uint8_t>(c.index), static_cast<uint8_t>(c.state), c.isMT,
                    c.number});
}

inline std::vector<std::string> strings(const hidl_vec<hidl_string>& v) {
    return std::vector<std::string>(v.begin(), v.end());
}

// 1.5's and 1.6's.
template <class Result>
DataCallResult dataCall(const Result& v) {
    DataCallResult c;
    c.cause = static_cast<int>(v.cause);
    c.cid = v.cid;
    c.active = static_cast<int>(v.active);
    c.mtu = v.mtuV4;
    c.ifname = v.ifname;
    for (const auto& a : v.addresses) c.addresses.push_back(a.address);
    for (const auto& g : v.gateways) c.gateways.push_back(g);
    for (const auto& d : v.dnses) c.dnses.push_back(d);
    return c;
}

template <class Result>
std::vector<DataCallResult> dataCalls(const hidl_vec<Result>& v) {
    std::vector<DataCallResult> out;
    for (const auto& c : v) out.push_back(dataCall(c));
    return out;
}

template <class Result>
Registration registration(const Result& v) {
    return {v.regState, static_cast<int>(v.rat)};
}

// 1.4 and 1.6 differ in LTE's and NR's, which have the older ones inside in 1.6.
inline Readings readings(const V1_4::SignalStrength& v, const V1_0::LteSignalStrength& lte,
                         int nr) {
    Readings r;
    r.signal.gsm = v.gsm.signalStrength;
    r.signal.wcdma = v.wcdma.rscp;
    r.signal.tdscdma = v.tdscdma.rscp;
    r.signal.lte = lte.rsrp;
    r.signal.nr = nr;
    r.rsrq = lte.rsrq;
    r.gsmAsu = v.gsm.signalStrength;
    r.wcdmaAsu = v.wcdma.base.signalStrength;
    r.lteAsu = lte.signalStrength;
    return r;
}

inline Readings readings(const V1_4::SignalStrength& v) {
    return readings(v, v.lte, v.nr.ssRsrp);
}

inline Readings readings(const V1_6::SignalStrength& v) {
    Readings r;
    r.signal.gsm = v.gsm.signalStrength;
    r.signal.wcdma = v.wcdma.rscp;
    r.signal.tdscdma = v.tdscdma.rscp;
    r.signal.lte = v.lte.base.rsrp;
    r.signal.nr = v.nr.base.ssRsrp;
    r.rsrq = v.lte.base.rsrq;
    r.gsmAsu = v.gsm.signalStrength;
    r.wcdmaAsu = v.wcdma.base.signalStrength;
    r.lteAsu = v.lte.base.signalStrength;
    return r;
}

// The answers go to `replies`, by their serial.
struct Response : stubs::HidlResponse {
    Replies* const replies;
    sp<V1_0::IRadio> radio;  // for what asks to be acknowledged, and calls nobody waits for

    Response(Replies* r, sp<V1_0::IRadio> hal) : replies(r), radio(std::move(hal)) {}

    void onInfo(const Info& info) override { done(info, {}); }
    void onInfo(const Info16& info) override { done(info, {}); }

    // False: nobody waits for it any more.
    template <class I>
    bool done(const I& info, std::any value) {
        // Checked: a Return left unchecked aborts the process when the HAL has died.
        if (info.type == V1_0::RadioResponseType::SOLICITED_ACK_EXP && radio != nullptr)
            radio->responseAcknowledgement().isOk();
        return replies->put(info.serial, static_cast<int>(info.error), std::move(value));
    }
    template <class I>
    Return<void> ok(const I& info, std::any value) {
        done(info, std::move(value));
        return Void();
    }

    // ---- the card ----
    Return<void> card(const Info& i, const V1_0::CardStatus& base,
                      std::vector<V1_0::AppStatus> apps) {
        return ok(i, Card{base.cardState, base.gsmUmtsSubscriptionAppIndex,
                          base.cdmaSubscriptionAppIndex,
                          static_cast<uint8_t>(base.universalPinState), std::move(apps)});
    }
    static std::vector<V1_0::AppStatus> apps(const hidl_vec<V1_0::AppStatus>& v) {
        return std::vector<V1_0::AppStatus>(v.begin(), v.end());
    }
    Return<void> getIccCardStatusResponse(const Info& i, const V1_0::CardStatus& v) override {
        return card(i, v, apps(v.applications));
    }
    Return<void> getIccCardStatusResponse_1_2(const Info& i, const V1_2::CardStatus& v) override {
        return card(i, v.base, apps(v.base.applications));
    }
    Return<void> getIccCardStatusResponse_1_4(const Info& i, const V1_4::CardStatus& v) override {
        return card(i, v.base.base, apps(v.base.base.applications));
    }
    Return<void> getIccCardStatusResponse_1_5(const Info& i, const V1_5::CardStatus& v) override {
        std::vector<V1_0::AppStatus> a;
        for (const auto& app : v.applications) a.push_back(app.base);
        return card(i, v.base.base.base, std::move(a));
    }

    Return<void> supplyIccPinForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPukForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPin2ForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> supplyIccPuk2ForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> changeIccPinForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> changeIccPin2ForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }
    Return<void> setFacilityLockForAppResponse(const Info& i, int32_t retries) override {
        return ok(i, Retries{retries});
    }

    // ---- the network ----
    Return<void> getSignalStrengthResponse_1_4(const Info& i,
                                               const V1_4::SignalStrength& v) override {
        return ok(i, readings(v));
    }
    Return<void> getSignalStrengthResponse_1_6(const Info16& i,
                                               const V1_6::SignalStrength& v) override {
        return ok(i, readings(v));
    }
    Return<void> getVoiceRegistrationStateResponse_1_5(const Info& i,
                                                       const V1_5::RegStateResult& v) override {
        return ok(i, registration(v));
    }
    Return<void> getDataRegistrationStateResponse_1_5(const Info& i,
                                                      const V1_5::RegStateResult& v) override {
        return ok(i, registration(v));
    }
    Return<void> getVoiceRegistrationStateResponse_1_6(const Info16& i,
                                                       const V1_6::RegStateResult& v) override {
        return ok(i, registration(v));
    }
    Return<void> getDataRegistrationStateResponse_1_6(const Info16& i,
                                                      const V1_6::RegStateResult& v) override {
        return ok(i, registration(v));
    }
    Return<void> getOperatorResponse(const Info& i, const hidl_string& longName,
                                     const hidl_string&, const hidl_string& numeric) override {
        return ok(i, Operator{longName, numeric});
    }

    // ---- calls, messages, the card's files ----
    Return<void> getCurrentCallsResponse(const Info& i, const hidl_vec<V1_0::Call>& v) override {
        Calls out;
        for (const auto& c : v) add(&out, c);
        return ok(i, std::move(out));
    }
    Return<void> getCurrentCallsResponse_1_2(const Info& i,
                                             const hidl_vec<V1_2::Call>& v) override {
        Calls out;
        for (const auto& c : v) add(&out, c.base);
        return ok(i, std::move(out));
    }
    Return<void> getCurrentCallsResponse_1_6(const Info16& i,
                                             const hidl_vec<V1_6::Call>& v) override {
        Calls out;
        for (const auto& c : v) add(&out, c.base.base);
        return ok(i, std::move(out));
    }
    Return<void> dialResponse(const Info& i) override { return ok(i, Done{}); }
    Return<void> acceptCallResponse(const Info& i) override { return ok(i, Done{}); }
    Return<void> hangupConnectionResponse(const Info& i) override { return ok(i, Done{}); }
    Return<void> setMuteResponse(const Info& i) override { return ok(i, Done{}); }
    Return<void> sendSmsResponse(const Info& i, const V1_0::SendSmsResult& v) override {
        return ok(i, v);
    }
    Return<void> sendSmsResponse_1_6(const Info16& i, const V1_0::SendSmsResult& v) override {
        return ok(i, v);
    }
    Return<void> acknowledgeLastIncomingGsmSmsResponse(const Info& i) override {
        return ok(i, Done{});
    }
    Return<void> iccIOForAppResponse(const Info& i, const V1_0::IccIoResult& v) override {
        return ok(i, v);
    }
    Return<void> getIMSIForAppResponse(const Info& i, const hidl_string& v) override {
        return ok(i, std::string(v).substr(0, 6));
    }

    // ---- the modem ----
    Return<void> getBasebandVersionResponse(const Info& i, const hidl_string& v) override {
        return ok(i, std::string(v));
    }
    Return<void> getDeviceIdentityResponse(const Info& i, const hidl_string& imei,
                                           const hidl_string& imeisv, const hidl_string&,
                                           const hidl_string&) override {
        return ok(i, Device{imei, imeisv});
    }

    // ---- data ----
    // Connected after we gave up waiting: not to be left connected with nobody knowing.
    template <class I>
    Return<void> setUp(const I& i, DataCallResult call) {
        const bool connected = static_cast<int>(i.error) == 0 && call.cause == 0;
        const int cid = call.cid;
        if (!done(i, std::move(call)) && connected) disconnect(0, cid);
        return Void();
    }
    void disconnect(int32_t serial, int cid) {
        const sp<V1_5::IRadio> hal = V1_5::IRadio::castFrom(radio).withDefault(nullptr);
        if (hal != nullptr)
            hal->deactivateDataCall_1_2(serial, cid, V1_2::DataRequestReason::NORMAL).isOk();
    }
    Return<void> setupDataCallResponse_1_5(const Info& i,
                                           const V1_5::SetupDataCallResult& v) override {
        return setUp(i, dataCall(v));
    }
    Return<void> setupDataCallResponse_1_6(const Info16& i,
                                           const V1_6::SetupDataCallResult& v) override {
        return setUp(i, dataCall(v));
    }
    // The list is asked for with 1.0's request: the older forms can answer it too.
    Return<void> getDataCallListResponse(
            const Info& i, const hidl_vec<V1_0::SetupDataCallResult>& v) override {
        std::vector<DataCallResult> out;
        for (const auto& c : v) {
            out.push_back({static_cast<int>(c.status), c.cid, c.active, c.mtu, c.ifname,
                           words(c.addresses), words(c.gateways), words(c.dnses)});
        }
        return ok(i, std::move(out));
    }
    Return<void> getDataCallListResponse_1_4(
            const Info& i, const hidl_vec<V1_4::SetupDataCallResult>& v) override {
        std::vector<DataCallResult> out;
        for (const auto& c : v) {
            out.push_back({static_cast<int>(c.cause), c.cid, static_cast<int>(c.active), c.mtu,
                           c.ifname, strings(c.addresses), strings(c.gateways),
                           strings(c.dnses)});
        }
        return ok(i, std::move(out));
    }
    Return<void> getDataCallListResponse_1_5(
            const Info& i, const hidl_vec<V1_5::SetupDataCallResult>& v) override {
        return ok(i, dataCalls(v));
    }
    Return<void> getDataCallListResponse_1_6(
            const Info16& i, const hidl_vec<V1_6::SetupDataCallResult>& v) override {
        return ok(i, dataCalls(v));
    }
};

}  // namespace igsi::cellular::hidl
