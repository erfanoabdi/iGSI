// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "dms.h"
#include "pds.h"
#include "qmux.h"
#include "services.h"

using namespace igsi::modem;

static Message request(uint8_t service, uint16_t id, Bytes tlvs = {}, uint8_t client = 1) {
    Message m;
    m.service = service;
    m.client = client;
    m.id = id;
    m.tlvs = tlvs;
    return m;
}

static Bytes one(uint8_t type, Bytes value) {
    Bytes b;
    tlv(b, type, value);
    return b;
}

static void services() {
    Services s;
    Phone none;
    Message r;
    Action a;
    auto ask = [&](const Phone& phone, const Message& m) {
        assert(s.answer(1, m, phone, &r, &a));
        return r.tlvs;
    };
    const Bytes ok{0, 0, 0, 0};
    // Nothing is said of the card before the HAL has spoken.
    assert(find(ask(none, request(kUim, 0x2f)), 0x02)[0] == 1);
    Phone empty = none;
    empty.slots[0].known = empty.slots[1].known = true;
    assert(find(ask(empty, request(kUim, 0x2f)), 0x10) ==
           (Bytes{0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    assert(find(ask(empty, request(kUim, 0x2e, one(1, {1, 0, 0, 0}))), 0x10) == (Bytes{1, 0, 0, 0}));
    // No card: not registered, no signal, and no dialling.
    assert(find(ask(empty, request(kNas, 0x24)), 0x01) == (Bytes{0, 2, 2, 0, 1, 0}));
    assert(ask(empty, request(kNas, 0x4f)).size() == 7);
    assert(find(ask(empty, request(kVoice, 0x20, one(1, {'1'}))), 0x02)[0] == 1);
    assert(a.kind == Action::kNone);
    // Registered on LTE: told to who asked.
    ask(empty, request(kNas, 0x03, {0x13, 1, 0, 1, 0x19, 1, 0, 1}));
    ask(empty, request(kVoice, 0x03));
    Phone in = empty;
    in.slots[0] = {true, true, true, true, false, 14, 1, 2, "Net", -70, -100, -10, {}};
    auto told = s.changed(empty, in);
    assert(told.size() == 2);
    assert(told[0].first == 1 && told[0].second.id == 0x24);
    assert(find(told[0].second.tlvs, 0x01) == (Bytes{1, 1, 1, 2, 1, 8}));
    assert(find(told[0].second.tlvs, 0x12) == (Bytes{1, 0, 2, 0, 3, 'N', 'e', 't'}));
    assert(told[1].second.id == 0x51);
    assert(find(told[1].second.tlvs, 0x14) == (Bytes{0xba, 0xf6, 0x9c, 0xff, 0, 0}));
    assert(s.changed(in, in).empty());
    // A call comes in (a made-up number) and goes.
    Phone ringing = in;
    ringing.slots[0].calls = {{1, 4, true, "123"}};
    told = s.changed(in, ringing);
    assert(told.size() == 1 && told[0].second.id == 0x2e);
    assert(find(told[0].second.tlvs, 0x01) == (Bytes{1, 1, 2, 0, 2, 2, 0, 0}));
    assert(find(told[0].second.tlvs, 0x10) == (Bytes{1, 1, 0, 3, '1', '2', '3'}));
    told = s.changed(ringing, in);
    assert(find(told[0].second.tlvs, 0x01)[2] == 9);
    assert(!s.answer(1, request(kVoice, 0x22, one(1, {1})), ringing, &r, &a));
    assert(a.kind == Action::kAnswer);
    assert(find(s.completed(request(kVoice, 0x22), a, {true}).tlvs, 0x10) == Bytes{1});
    assert(!s.answer(1, request(kVoice, 0x20, one(1, {'1', '2'})), in, &r, &a));
    assert(a.kind == Action::kDial && a.number == "12");
    // Sending: the PDU as it came; the HAL's reference goes back.
    assert(!s.answer(1, request(kWms, 0x20, one(1, {6, 3, 0, 0, 0x11, 0x22})), in, &r, &a));
    assert(a.kind == Action::kSendSms && a.pdu == (Bytes{0, 0x11, 0x22}));
    r = s.completed(request(kWms, 0x20), a, {true, 7});
    assert(find(r.tlvs, 0x02) == ok && find(r.tlvs, 0x01) == (Bytes{7, 0}));
    assert(find(s.completed(request(kWms, 0x20), a, {false}).tlvs, 0x02)[0] == 1);
    assert(find(ask(in, request(kWms, 0x20, one(1, {6, 9, 0, 0}))), 0x02)[0] == 1);
    // Receiving: acknowledged to the network only when iOS does.
    assert(s.incoming(0, {0, 4}).empty());
    ask(in, request(kWms, 0x01, one(0x10, {1})));
    told = s.incoming(0, {0, 4});
    assert(told.size() == 1);
    assert(find(told[0].second.tlvs, 0x11) == (Bytes{0, 1 + 1, 0, 0, 0, 6, 2, 0, 0, 4}));
    assert(!s.answer(1, request(kWms, 0x37, one(1, {2, 0, 0, 0, 1, 1})), in, &r, &a));
    assert(a.kind == Action::kAckSms && a.stored);
    assert(find(ask(in, request(kWms, 0x37, one(1, {2, 0, 0, 0, 1, 1}))), 0x02)[0] == 1);
    // A released client hears nothing more.
    s.releaseAll();
    assert(s.changed(empty, in).empty());
}

int main() {
    // CTL get client id for DMS, transaction 3.
    const Bytes request{1, 0x0f, 0, 0, 0, 0, 0, 3, 0x22, 0, 4, 0, 1, 1, 0, 2};
    Message m;
    assert(parse(Bytes(request.begin(), request.begin() + 5), &m) == 0);
    assert(parse(request, &m) == 16);
    assert(m.service == kCtl && m.transaction == 3 && m.id == 0x22);
    assert(find(m.tlvs, 1) == Bytes{2});
    Control control;
    const Bytes answer = frame(control.answer(m));
    const Bytes want{1,    0x17, 0, 0x80, 0, 0, 1, 3, 0x22, 0, 12, 0,
                     2,    4,    0, 0,    0, 0, 0,  // result
                     1,    2,    0, 2,    1};
    assert(answer == want);
    // A service's request has a two-byte transaction.
    const Bytes dms{1, 0x0c, 0, 0, kDms, 1, 0, 0x34, 0x12, 0x25, 0, 0, 0};
    assert(parse(dms, &m) == 13);
    assert(m.transaction == 0x1234 && m.id == 0x25 && m.tlvs.empty());
    assert(parse(Bytes{2, 0, 0}, &m) == -1);
    // Each client gets the IMEI of the SIM it bound to (made-up numbers).
    Identity identity{"FW1", {"000000000000001", "000000000000002"}, {"01", "02"}};
    DeviceManagement device;
    auto ask = [&](uint16_t id, Bytes tlvs = {}) {
        Message request;
        request.service = kDms;
        request.client = 4;
        request.id = id;
        request.tlvs = tlvs;
        return device.answer(request, identity).tlvs;
    };
    assert(find(ask(0x25), 0x11).back() == '1');
    assert(find(ask(0x54, {1, 4, 0, 2, 0, 0, 0}), 0x02) == (Bytes{0, 0, 0, 0}));
    assert(find(ask(0x25), 0x11).back() == '2');
    assert(find(ask(0x23), 0x01) == (Bytes{'F', 'W', '1'}));
    assert(find(ask(0x24), 0x02)[0] == 1);
    // The position service reads back the tracking it was set to.
    Position position;
    auto pds = [&](uint16_t id, Bytes tlvs = {}) {
        Message request;
        request.service = kPds;
        request.id = id;
        request.tlvs = tlvs;
        return position.answer(request).tlvs;
    };
    assert(find(pds(0x20), 0x01) == (Bytes{1, 1}));
    pds(0x21, {1, 1, 0, 1});
    assert(find(pds(0x20), 0x01) == (Bytes{1, 2}));
    pds(0x21, {1, 1, 0, 0});
    assert(find(pds(0x20), 0x01) == (Bytes{1, 1}));
    services();
    printf("ok\n");
}
