// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "audio.h"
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

// A made-up USIM: one transparent file of 300 bytes and one of records.
struct Card : Backend {
    std::vector<SimIo> sent;
    bool simIo(int, const SimIo& io, uint8_t* sw1, uint8_t* sw2, std::vector<uint8_t>* data) override {
        sent.push_back(io);
        *sw1 = 0x90;
        *sw2 = 0;
        if (io.file == 0x1234) {
            *sw1 = 0x6a, *sw2 = 0x82;  // no such file
            return true;
        }
        const bool records = io.file == 0x6f40;
        if (io.command == kGetResponse) {
            *data = records ? std::vector<uint8_t>{0x62, 11, 0x82, 5, 0x42, 0x21, 0, 30, 2, 0x83, 2, 0x6f, 0x40}
                            : std::vector<uint8_t>{0x62, 12, 0x82, 2, 0x41, 0x21, 0x83, 2, 0x6f, 0x07, 0x80, 2, 1, 44};
        } else if (io.command == kReadBinary) {
            data->assign(io.p3, static_cast<uint8_t>(io.p2));
        } else {
            data->assign(io.p3, static_cast<uint8_t>(io.p1));
        }
        return true;
    }
};

static void files() {
    Services s;
    Phone phone;
    phone.slots[0].known = phone.slots[1].known = true;
    phone.slots[0].present = true;
    Message r;
    Action a;
    // A card whose applications the HAL has not listed yet is not spoken of.
    assert(s.answer(1, request(kUim, 0x2f), phone, &r, &a) && find(r.tlvs, 0x02)[0] == 1);
    phone.slots[0].apps = {{2, 5, 3, 1, false, {0xa0, 0x87}}};
    phone.slots[0].gsmApp = 0;
    assert(s.answer(1, request(kUim, 0x2f), phone, &r, &a));
    assert(find(r.tlvs, 0x10) == (Bytes{0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2,
                                        1, 0, 3, 10, 0, 1,
                                        2, 7, 2, 0, 0, 0, 2, 0xa0, 0x87, 0, 3, 3, 10, 1, 3, 10,
                                        0, 0, 0, 0, 0, 0}));
    Card card;
    auto file = [&](uint16_t id, uint16_t ef, Bytes extra, Outcome* o) {
        Bytes t;
        tlv(t, 0x01, {0, 0});                                   // the first line's application
        tlv(t, 0x02, {static_cast<uint8_t>(ef & 0xff), static_cast<uint8_t>(ef >> 8), 4,
                      0x00, 0x3f, 0xff, 0x7f});                 // 3F00 7FFF
        if (!extra.empty()) tlv(t, 0x03, extra);
        const Message m = request(kUim, id, t);
        assert(!s.answer(1, m, phone, &r, &a) && a.kind == Action::kFile && a.slot == 0);
        o->file = readFile(card, a.slot, a.file);
        o->ok = o->file.ok();
        return s.completed(m, a, *o).tlvs;
    };
    Outcome o;
    // All of a 300-byte file: in two commands.
    Bytes t = file(0x20, 0x6f07, {0, 0, 0, 0}, &o);
    assert(card.sent.size() == 3 && card.sent[1].p3 == 255 && card.sent[2].p2 == 255 && card.sent[2].p3 == 45);
    assert(card.sent[0].path == "3F007FFF" && card.sent[0].aid == "A087" && card.sent[0].file == 0x6f07);
    assert(find(t, 0x10) == (Bytes{0x90, 0}) && find(t, 0x11).size() == 302 && get16(find(t, 0x11).data()) == 300);
    t = file(0x21, 0x6f40, {2, 0, 0, 0}, &o);
    assert(card.sent.back().command == kReadRecord && card.sent.back().p1 == 2 && card.sent.back().p2 == 4);
    assert(find(t, 0x11).size() == 32);
    t = file(0x24, 0x6f40, {}, &o);
    const Bytes attributes = find(t, 0x11);
    assert(Bytes(attributes.begin(), attributes.begin() + 9) == (Bytes{0, 0, 0x40, 0x6f, 2, 30, 0, 2, 0}));
    // The card's refusal reaches iOS with its status words.
    t = file(0x24, 0x1234, {}, &o);
    assert(find(t, 0x02)[0] == 1 && find(t, 0x10) == (Bytes{0x6a, 0x82}) && find(t, 0x11).empty());
    // Nothing but reads was sent; a PIN request is not answered at all.
    for (const SimIo& io : card.sent)
        assert(io.command == kReadBinary || io.command == kReadRecord || io.command == kGetResponse);
    assert(s.answer(1, request(kUim, 0x26), phone, &r, &a) && find(r.tlvs, 0x02)[0] == 1);
    // A SIM's answer to GET RESPONSE (TS 51.011).
    FileInfo info;
    assert(parseFileInfo({0, 0, 0, 56, 0x6f, 0x40, 4, 0, 0, 0, 0, 1, 2, 1, 28}, &info));
    assert(info.size == 56 && info.type == 2 && info.recordSize == 28 && info.records == 2);
    assert(!parseFileInfo({0x62, 40}, &info));
}

// CommCenter's audio client: the mute button, and an answer to everything else.
static void audio() {
    Message request;
    request.service = kAudio;
    request.client = 1;
    std::optional<bool> mute;
    auto ask = [&](uint16_t id, const Bytes& tlvs) {
        request.id = id;
        request.tlvs = tlvs;
        const Message r = answerAudio(request, &mute);
        assert(r.service == kAudio && r.client == 1 && r.id == id);
        return find(r.tlvs, 0x02);
    };
    const Bytes done{0, 0, 0, 0};
    assert(ask(0x003b, {1, 1, 0, 1}) == done && mute == true);
    assert(ask(0x003b, {1, 1, 0, 0}) == done && mute == false);
    assert(ask(0x003b, {}) != done && !mute);
    assert(ask(0x0020, {0x10, 4, 0, 1, 0, 0, 0}) == done && !mute);
    assert(ask(0x0099, {}) != done && !mute);

    // The service is offered: CommCenter asks for no client of one that is not listed.
    Control control;
    request.service = kCtl;
    request.id = 0x0021;
    request.tlvs.clear();
    const Bytes list = find(control.answer(request).tlvs, 0x01);
    bool there = false;
    for (size_t i = 1; i + 5 <= list.size(); i += 5) there |= list[i] == kAudio;
    assert(there);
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
    audio();
    services();
    files();
    printf("ok\n");
}
