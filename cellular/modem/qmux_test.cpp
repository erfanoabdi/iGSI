// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "data.h"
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
    // Nothing but reads was sent; a PIN request without its PIN is turned down.
    for (const SimIo& io : card.sent)
        assert(io.command == kReadBinary || io.command == kReadRecord || io.command == kGetResponse);
    assert(s.answer(1, request(kUim, 0x26), phone, &r, &a) && find(r.tlvs, 0x02)[0] == 1 && a.kind == Action::kNone);
    // A SIM's answer to GET RESPONSE (TS 51.011).
    FileInfo info;
    assert(parseFileInfo({0, 0, 0, 56, 0x6f, 0x40, 4, 0, 0, 0, 0, 1, 2, 1, 28}, &info));
    assert(info.size == 56 && info.type == 2 && info.recordSize == 28 && info.records == 2);
    assert(!parseFileInfo({0x62, 40}, &info));
}

static void pins() {
    Services s;
    Phone phone;
    phone.slots[0].known = phone.slots[1].known = true;
    phone.slots[0].present = true;
    phone.slots[0].apps = {{2, 2, 1, 1, false, {0xa0, 0x87}}};
    phone.slots[0].gsmApp = 0;
    Message r;
    Action a;
    auto pin = [&](uint16_t id, Bytes v, uint8_t session = 6) {
        Bytes t;
        tlv(t, 0x01, {session, 0});
        tlv(t, 0x02, v);
        return request(kUim, id, t);
    };
    // Verify: id, length, the PIN (made-up ones). The card's session takes the line's application.
    const Message verify = pin(0x26, {1, 4, '1', '2', '3', '4'});
    assert(!s.answer(1, verify, phone, &r, &a));
    assert(a.kind == Action::kPin && a.pin.op == PinRequest::kVerify && a.pin.number == 1 &&
           a.pin.value == "1234" && a.pin.aid == "A087" && a.slot == 0);
    // A second while the first is with the card: turned down, nothing sent.
    Action b;
    assert(s.answer(1, verify, phone, &r, &b) && b.kind == Action::kNone);
    assert(get16(&find(r.tlvs, 0x02)[2]) == 23);
    // Wrong, two tries left: the HAL's count, to iOS and into the card status.
    Outcome o;
    o.pin = {true, 3, 2};
    Bytes t = s.completed(verify, a, o).tlvs;
    assert(get16(&find(t, 0x02)[2]) == 12 && find(t, 0x10) == (Bytes{2, 10}));
    auto status = [&] {
        assert(s.answer(1, request(kUim, 0x2f), phone, &r, &b));
        return find(r.tlvs, 0x10);
    };
    // ... PIN1's state, tries, PUK's tries, after the application's identifier.
    Bytes card = status();
    assert(card[24] == 0 && card[25] == 1 && card[26] == 2 && card[27] == 10);
    // The last try: blocked.
    assert(!s.answer(1, verify, phone, &r, &a));
    o.pin = {true, 3, 0};
    assert(get16(&find(s.completed(verify, a, o).tlvs, 0x02)[2]) == 35);
    // PUK and a new PIN.
    const Message unblock = pin(0x27, {1, 8, '1', '1', '1', '1', '1', '1', '1', '1', 4, '0', '0', '0', '0'});
    assert(!s.answer(1, unblock, phone, &r, &a));
    assert(a.pin.op == PinRequest::kUnblock && a.pin.value == "11111111" && a.pin.newValue == "0000");
    o.pin = {true, 3, 9};
    t = s.completed(unblock, a, o).tlvs;
    assert(get16(&find(t, 0x02)[2]) == 12 && find(t, 0x10) == (Bytes{0, 9}));
    // No count from the HAL: none made up.
    assert(!s.answer(1, unblock, phone, &r, &a));
    o.pin = {true, 2, -1};
    t = s.completed(unblock, a, o).tlvs;
    assert(get16(&find(t, 0x02)[2]) == 3 && find(t, 0x10).empty());
    // Another error says nothing of the tries, whatever number comes with it.
    assert(!s.answer(1, verify, phone, &r, &a));
    o.pin = {true, 2, 0};
    assert(find(s.completed(verify, a, o).tlvs, 0x10).empty() && status()[26] == 3);
    // No answer at all: an error, and the slot is free again.
    assert(!s.answer(1, verify, phone, &r, &a));
    o.pin = {};
    t = s.completed(verify, a, o).tlvs;
    assert(find(t, 0x02)[0] == 1 && find(t, 0x10).empty());
    // Protection on and off, change, PIN 2.
    assert(!s.answer(1, pin(0x25, {1, 0, 4, '1', '2', '3', '4'}), phone, &r, &a));
    assert(a.pin.op == PinRequest::kProtect && !a.pin.enable);
    o.pin = {true, 0, 3};
    assert(find(s.completed(verify, a, o).tlvs, 0x02) == (Bytes{0, 0, 0, 0}));
    assert(!s.answer(1, pin(0x28, {2, 4, '1', '2', '3', '4', 4, '5', '6', '7', '8'}), phone, &r, &a));
    assert(a.pin.op == PinRequest::kChange && a.pin.number == 2 && a.pin.newValue == "5678");
    s.completed(verify, a, o);
    // What is no PIN never reaches the card.
    for (const Message& bad : {pin(0x26, {1, 3, '1', '2', '3'}), pin(0x26, {1, 4, '1', '2', 'a', '4'}),
                               pin(0x26, {1, 5, '1', '2', '3', '4'}), pin(0x26, {4, 4, '1', '2', '3', '4'}),
                               pin(0x26, {1, 4, '1', '2', '3', '4', 0}),
                               pin(0x27, {1, 4, '1', '2', '3', '4', 4, '1', '2', '3', '4'}),
                               pin(0x25, {1, 2, 4, '1', '2', '3', '4'}), pin(0x26, {}),
                               pin(0x26, {1, 4, '1', '2', '3', '4'}, 1 + 6)}) {
        assert(s.answer(1, bad, phone, &r, &a) && a.kind == Action::kNone);
        assert(find(r.tlvs, 0x02)[0] == 1);
    }
}

static void mobileData() {
    DataService d;
    Phone phone;
    phone.slots[0].known = phone.slots[1].known = true;
    phone.slots[0].present = phone.slots[0].registered = phone.slots[0].data = true;
    phone.slots[0].rat = 14;
    Message r;
    std::vector<Told> more;
    auto wds = [&](uint16_t id, Bytes tlvs = {}, uint8_t client = 3) {
        more.clear();
        return d.answer(1, request(kWds, id, tlvs, client), phone, &r, &more);
    };
    auto error = [](const Bytes& t) { return get16(&find(t, 0x02)[2]); };
    auto text = [](const char* s) { return Bytes(s, s + strlen(s)); };
    // Nothing said yet: no switch, nothing held.
    assert(d.wish() == DataWish{});
    assert(wds(0x00a2) && error(r.tlvs) == 0);
    assert(wds(0x00af, one(1, {1, 0, 0, 0})) && error(r.tlvs) == 0);
    assert(wds(0x5566, one(0x10, {1})) && d.wish().enabled[0] == true);
    // A profile iOS keeps, then a connection through it.
    Bytes made;
    tlv(made, 0x01, {0});
    tlv(made, 0x10, text("p"));
    tlv(made, 0x14, text("web.example"));
    tlv(made, 0x1b, text("u"));
    assert(wds(0x0027, made) && find(r.tlvs, 0x01) == (Bytes{0, 1}));
    assert(wds(0x002a) && find(r.tlvs, 0x01) == (Bytes{1, 0, 1, 1, 'p'}));
    assert(wds(0x002b, one(1, {0, 1})) && find(r.tlvs, 0x14) == text("web.example"));
    assert(wds(0x002b, one(1, {0, 9})) && error(r.tlvs) == 10);
    assert(!wds(0x0020, one(0x31, {1})));
    DataWish w = d.wish();
    assert(w.held && w.seq == 1 && w.slot == 0 && !w.roaming && w.apn.apn == "web.example" &&
           w.apn.user == "u");
    // Not answered until the radio has said.
    Phone before = phone;
    assert(d.changed(before, phone).empty());
    phone.data = {1, true, 0, "web.example", 0xc0000202, 0xc0000201, {0xc0000235}, 30, 1400};
    auto told = d.changed(before, phone);
    assert(told.size() == 2 && !told[0].indication && told[0].message.id == 0x20);
    const Bytes handle = find(told[0].message.tlvs, 0x01);
    assert(handle.size() == 4 && error(told[0].message.tlvs) == 0);
    assert(told[1].indication && find(told[1].message.tlvs, 0x01) == (Bytes{2, 0}));
    assert(wds(0x0022) && find(r.tlvs, 0x01) == Bytes{2});
    assert(wds(0x002d) && find(r.tlvs, 0x1e) == (Bytes{2, 2, 0, 0xc0}) &&
           find(r.tlvs, 0x21) == (Bytes{0xfc, 0xff, 0xff, 0xff}) &&
           find(r.tlvs, 0x15) == (Bytes{0x35, 2, 0, 0xc0}));
    assert(wds(0x0021, one(1, {9, 0, 0, 0})) && error(r.tlvs) == 9);
    // Stopped by iOS.
    assert(wds(0x0021, one(1, handle)) && error(r.tlvs) == 0 && !d.wish().held);
    assert(more.size() == 1 && find(more[0].message.tlvs, 0x01) == (Bytes{1, 0}));
    assert(wds(0x002d) && error(r.tlvs) == 15);
    // Lost by the radio: the client is told.
    assert(!wds(0x0020, one(0x14, text("web.example"))));
    phone.data.seq = 2;
    d.changed(before, phone);
    Phone lost = phone;
    lost.data.up = false;
    told = d.changed(phone, lost);
    assert(told.size() == 1 && find(told[0].message.tlvs, 0x01) == (Bytes{1, 0}) && !d.wish().held);
    // Refused by the radio.
    assert(!wds(0x0020, one(0x14, text("web.example"))));
    lost.data.seq = 3;
    told = d.changed(phone, lost);
    assert(told.size() == 1 && error(told[0].message.tlvs) == 14 && !d.wish().held);
    // Stopped before the radio answered: both requests are answered.
    assert(!wds(0x0020, one(0x14, text("web.example"))));
    assert(wds(0x0021, one(1, {4, 0, 0, 0})) && error(r.tlvs) == 0);
    assert(more.size() == 1 && error(more[0].message.tlvs) == 14 && !d.wish().held);
    // No IMS, no IPv6: nothing is asked of the radio.
    const uint32_t seq = d.wish().seq;
    assert(wds(0x0020, one(0x14, text("IMS"))) && error(r.tlvs) == 14);
    assert(wds(0x0020, one(0x14, text("ims.mnc001.mcc001.gprs"))) && error(r.tlvs) == 14);
    assert(wds(0x004d, one(1, {6}), 4) && wds(0x0020, {}, 4) && error(r.tlvs) == 14);
    assert(find(r.tlvs, 0x11) == (Bytes{6, 0, 50, 0}));
    // A second, different connection is not the first.
    assert(!wds(0x0020, one(0x14, text("web.example"))));
    assert(wds(0x0020, one(0x14, text("mms.example")), 5) && error(r.tlvs) == 14);
    d.release(kWds, 3);
    assert(!d.wish().held && d.wish().seq == seq + 1);
    // The switch is each SIM's: off for the second leaves the first on.
    assert(wds(0x00af, one(1, {2, 0, 0, 0}), 7) && wds(0x5566, one(0x10, {0}), 7));
    assert(d.wish().enabled[0] == true && d.wish().enabled[1] == false);
    // iOS's data line holds with nothing open.
    assert(wds(0x5569, one(0x10, {2})) && error(r.tlvs) == 0 && d.wish().line == 1 && !d.wish().held);
    assert(wds(0x5569, one(0x10, {1})) && d.wish().line == 0);
    // Stopped while still being made: iOS has no handle to name.
    assert(!wds(0x0020, one(0x14, text("web.example")), 8));
    assert(wds(0x0021, one(1, {0, 0, 0, 0}), 8) && error(r.tlvs) == 0 && more.size() == 1);
    assert(!d.wish().held);
    // A profile that is not the Internet's (MMS here) is not connected through.
    Bytes mms;
    tlv(mms, 0x01, {0});
    tlv(mms, 0x14, text("mms.example"));
    tlv(mms, 0xdd, {4, 0, 0, 0, 0, 0, 0, 0});
    assert(wds(0x0027, mms));
    const uint8_t index = find(r.tlvs, 0x01)[1];
    assert(wds(0x0020, one(0x31, {index})) && error(r.tlvs) == 14);
    // Delete all: they are gone, and it is refused, which iOS does not wait on.
    assert(wds(0x00cd, one(1, {3})) && error(r.tlvs) == 71 && more.empty());
    assert(wds(0x002a) && find(r.tlvs, 0x01) == Bytes{0});
    // Switched off.
    assert(wds(0x5566, one(0x10, {0})) && d.wish().enabled[0] == false);
    assert(wds(0x0020, {}) && error(r.tlvs) == 14);
    // The second SIM, roaming: asked for then, Data Roaming is on.
    assert(wds(0x5566, one(0x10, {1}), 7));
    phone.slots[1] = phone.slots[0];
    phone.slots[1].roaming = true;
    assert(wds(0x00af, one(1, {2, 0, 0, 0}), 6) && !wds(0x0020, {}, 6));
    assert(d.wish().slot == 1 && d.wish().roaming && d.wish().apn.apn.empty());
    // DSD: the system data can go over, told of a change to who asked.
    d.releaseAll();
    assert(d.answer(1, request(kDsd, 0x25, one(0x11, {1})), phone, &r, &more));
    assert(d.answer(1, request(kDsd, 0x24), phone, &r, &more));
    assert(find(r.tlvs, 0x10) == (Bytes{1, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    Phone none = phone;
    none.slots[1].data = false;  // the data line, as iOS last had it
    told = d.changed(phone, none);
    assert(told.size() == 1 && told[0].message.id == 0x26 && find(told[0].message.tlvs, 0x10) == Bytes{0});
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
    pins();
    mobileData();
    printf("ok\n");
}
