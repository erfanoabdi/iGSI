// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "radio_hidl_answers.h"

using namespace igsi::cellular;
using namespace igsi::cellular::hidl;

template <class T>
static T answer(Replies& replies, int32_t serial) {
    auto r = replies.take(serial, std::chrono::seconds(0));
    assert(r && r->error == 0 && std::any_cast<T>(&r->value));
    return std::move(*std::any_cast<T>(&r->value));
}

template <class I = Info>
static I info(int32_t serial) {
    I i = {};
    i.serial = serial;
    return i;
}

int main() {
    Replies replies;
    sp<Response> r = new Response(&replies, nullptr);

    // The card, in the newest form: its applications are beside the older struct.
    V1_5::CardStatus card = {};
    card.base.base.base.cardState = V1_0::CardState::PRESENT;
    card.base.base.base.gsmUmtsSubscriptionAppIndex = 0;
    card.base.base.base.cdmaSubscriptionAppIndex = -1;
    card.applications.resize(1);
    card.applications[0].base.appState = V1_0::AppState::READY;
    card.applications[0].base.aidPtr = "A0000000871002";
    int32_t n = replies.next();
    r->getIccCardStatusResponse_1_5(info(n), card);
    const Card c = answer<Card>(replies, n);
    assert(c.state == V1_0::CardState::PRESENT && c.gsmApp == 0 && c.apps.size() == 1);
    assert(c.apps[0].appState == V1_0::AppState::READY && c.apps[0].aidPtr == card.applications[0].base.aidPtr);

    // Signal strength, 1.4 and 1.6.
    V1_4::SignalStrength s14 = {};
    s14.gsm.signalStrength = 99;
    s14.lte.rsrp = 95;
    s14.lte.rsrq = 10;
    s14.lte.signalStrength = 25;
    s14.nr.ssRsrp = 0x7fffffff;
    n = replies.next();
    r->getSignalStrengthResponse_1_4(info(n), s14);
    Readings v = answer<Readings>(replies, n);
    assert(v.signal.lte == 95 && v.rsrq == 10 && v.lteAsu == 25 && v.gsmAsu == 99);
    V1_6::SignalStrength s16 = {};
    s16.lte.base.rsrp = 101;
    s16.nr.base.ssRsrp = 77;
    s16.wcdma.rscp = 40;
    s16.wcdma.base.signalStrength = 12;
    n = replies.next();
    r->getSignalStrengthResponse_1_6(info<Info16>(n), s16);
    v = answer<Readings>(replies, n);
    assert(v.signal.lte == 101 && v.signal.nr == 77 && v.signal.wcdma == 40 && v.wcdmaAsu == 12);

    V1_6::RegStateResult reg = {};
    reg.regState = V1_0::RegState::REG_ROAMING;
    reg.rat = V1_4::RadioTechnology::NR;
    n = replies.next();
    r->getDataRegistrationStateResponse_1_6(info<Info16>(n), reg);
    const Registration got = answer<Registration>(replies, n);
    assert(got.state == V1_0::RegState::REG_ROAMING && got.rat == 20);

    // Voice calls only.
    hidl_vec<V1_6::Call> calls(2);
    calls[0].base.base.isVoice = true;
    calls[0].base.base.index = 1;
    calls[0].base.base.number = "123";
    calls[1].base.base.isVoice = false;
    n = replies.next();
    r->getCurrentCallsResponse_1_6(info<Info16>(n), calls);
    const Calls list = answer<Calls>(replies, n);
    assert(list.size() == 1 && list[0].index == 1);

    V1_5::SetupDataCallResult data = {};
    data.cid = 3;
    data.active = V1_4::DataConnActiveStatus::ACTIVE;
    data.ifname = "rmnet0";
    data.mtuV4 = 1400;
    data.addresses.resize(1);
    data.addresses[0].address = "192.0.2.2/30";
    data.gateways = {"192.0.2.1"};
    data.dnses = {"192.0.2.53"};
    n = replies.next();
    r->setupDataCallResponse_1_5(info(n), data);
    const DataCallResult d = answer<DataCallResult>(replies, n);
    assert(d.cid == 3 && d.ifname == "rmnet0" && d.mtu == 1400 && d.active != 0);
    DataCall out;
    assert(setAddresses(d.addresses, d.gateways, d.dnses, &out) && out.address == "192.0.2.2");

    // The same list through the older answers a 1.5 HAL may give.
    V1_0::SetupDataCallResult old = {};
    old.cid = 4;
    old.active = 2;
    old.mtu = 1500;
    old.ifname = "rmnet1";
    old.addresses = "2001:db8::2/64 192.0.2.6/30";
    old.gateways = "192.0.2.5";
    old.dnses = "192.0.2.53 192.0.2.54";
    n = replies.next();
    r->getDataCallListResponse(info(n), {old});
    auto lists = answer<std::vector<DataCallResult>>(replies, n);
    assert(lists.size() == 1 && lists[0].cid == 4 && lists[0].active == 2);
    assert(lists[0].addresses.size() == 2 && lists[0].dnses.size() == 2);

    V1_4::SetupDataCallResult older = {};
    older.cid = 5;
    older.active = V1_4::DataConnActiveStatus::DORMANT;
    older.mtu = 1280;
    older.addresses = {"192.0.2.10/30"};
    n = replies.next();
    r->getDataCallListResponse_1_4(info(n), {older});
    lists = answer<std::vector<DataCallResult>>(replies, n);
    assert(lists.size() == 1 && lists[0].cid == 5 && lists[0].active != 0 &&
           lists[0].mtu == 1280 && lists[0].addresses[0] == "192.0.2.10/30");

    // A plain answer carries its error; one nobody waits for is dropped.
    n = replies.next();
    Info16 failed = info<Info16>(n);
    failed.error = V1_6::RadioError::REQUEST_NOT_SUPPORTED;
    r->setRadioPowerResponse_1_6(failed);
    auto reply = replies.take(n, std::chrono::seconds(0));
    assert(reply && reply->error == 6);
    r->setRadioPowerResponse_1_5(info(12345));

    puts("OK");
    return 0;
}
