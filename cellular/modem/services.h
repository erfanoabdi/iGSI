// SPDX-License-Identifier: GPL-3.0-or-later
// QMI's network access (NAS), card (UIM), message (WMS) and voice services, from what the
// radio HAL says. TLVs as libqmi documents them. Pure: modem/qmux_test.cpp.
//
// PINs and PUKs go to the card only as iOS sends what the user typed: once, never repeated,
// never logged. Data (WDS) is in data.h. Nothing else is written to the card.
#pragma once
#include <deque>
#include <set>
#include <tuple>

#include "audio.h"
#include "phone.h"
#include "qmux.h"
#include "uim.h"

namespace igsi::modem {

inline void put32(Bytes& b, uint32_t v) {
    put16(b, v & 0xffff);
    put16(b, v >> 16);
}

// What a request needs of the radio before it can be answered.
struct Action {
    enum Kind { kNone, kSendSms, kAckSms, kDial, kAnswer, kHangup, kFile, kPin } kind = kNone;
    FileRequest file;
    PinRequest pin;
    int slot = 0;
    Bytes pdu;
    std::string number;
    int index = 0;
    bool stored = false;
};

struct Outcome {
    bool ok = false;
    uint16_t ref = 0;
    FileAnswer file;
    PinResult pin;
};

class Services {
  public:
    static bool handles(uint8_t service) {
        return service == kNas || service == kUim || service == kWms || service == kVoice;
    }

    // False: nothing to answer yet, `action` is to be done and then completed().
    bool answer(int channel, const Message& request, const Phone& phone, Message* out, Action* action) {
        Message r = request;
        r.tlvs.clear();
        action->kind = Action::kNone;
        action->slot = subscription_[request.service][request.client];
        switch (request.service) {
            case kNas: network(channel, request, phone.slots[action->slot], r); break;
            case kUim: card(channel, request, phone, r, action); break;
            case kWms: messages(channel, request, r, action); break;
            case kVoice: voice(channel, request, phone.slots[action->slot], r, action); break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
        if (action->kind != Action::kNone) return false;
        *out = r;
        return true;
    }

    // The response to a request whose action has been done.
    Message completed(const Message& request, const Action& action, const Outcome& outcome) {
        Message r = request;
        r.tlvs.clear();
        if (action.kind == Action::kPin) {
            pinDone(action, outcome.pin, r.tlvs);
            return r;
        }
        result(r.tlvs, outcome.ok ? 0 : kQmiGeneral);
        if (action.kind == Action::kFile) {
            fileTlvs(action.file, outcome.file, r.tlvs);
        } else if (outcome.ok) {
            if (action.kind == Action::kSendSms) {
                Bytes id;
                put16(id, outcome.ref);
                tlv(r.tlvs, 0x01, id);
            } else if (action.kind == Action::kDial || action.kind == Action::kAnswer ||
                       action.kind == Action::kHangup) {
                tlv(r.tlvs, 0x10,
                    {static_cast<uint8_t>(action.kind == Action::kDial ? outcome.ref : action.index)});
            }
        }
        return r;
    }

    // What the clients that asked to be told are to hear of a change. With the channel of each.
    std::vector<std::pair<int, Message>> changed(const Phone& before, const Phone& after) {
        std::vector<std::pair<int, Message>> out;
        // Another card has its own counts of tries.
        for (int i = 0; i < kSlots; i++)
            if (after.slots[i].known && !after.slots[i].present) tries_[i][0] = tries_[i][1] = {};
        for (const Client& c : clients_) {
            const int slot = subscription_[c.service][c.id];
            const Slot &was = before.slots[slot], &is = after.slots[slot];
            auto say = [&](uint16_t id, const Bytes& tlvs) {
                Message m;
                m.service = c.service;
                m.client = c.id;
                m.id = id;
                m.tlvs = tlvs;
                out.push_back({c.channel, m});
            };
            if (c.service == kNas && c.what == kServing) {
                Bytes t, u;
                serving(was, t);
                serving(is, u);
                if (t != u) say(0x0024, u);
            } else if (c.service == kNas && c.what == kStrength) {
                Bytes t, u;
                signal(was, t);
                signal(is, u);
                if (t != u && !u.empty()) say(0x0051, u);
            } else if (c.service == kUim) {
                Bytes t, u;
                cardStatus(before, t);
                cardStatus(after, u);
                if (t != u && !u.empty()) say(0x0032, u);
            } else if (c.service == kVoice && was.calls != is.calls) {
                Bytes t;
                std::vector<Call> calls = is.calls;
                // One that is gone is said to have ended, once.
                for (const Call& old : was.calls) {
                    bool there = false;
                    for (const Call& call : is.calls) there |= call.index == old.index;
                    if (!there) {
                        calls.push_back(old);
                        calls.back().state = kGone;
                    }
                }
                callList(calls, 0x01, 0x10, t);
                say(0x002e, t);
            }
        }
        return out;
    }

    // The card's status to who asked for it: after a PIN try, which changes how many are left.
    std::vector<std::pair<int, Message>> cardChanged(const Phone& phone) {
        std::vector<std::pair<int, Message>> out;
        Bytes t;
        cardStatus(phone, t);
        if (t.empty()) return out;
        for (const Client& c : clients_) {
            if (c.service != kUim) continue;
            Message m;
            m.service = c.service;
            m.client = c.id;
            m.id = 0x0032;
            m.tlvs = t;
            out.push_back({c.channel, m});
        }
        return out;
    }

    // A message the network has sent, to every client that asked for them.
    std::vector<std::pair<int, Message>> incoming(int slot, const Bytes& pdu) {
        std::vector<std::pair<int, Message>> out;
        const uint32_t transaction = ++transaction_;
        for (const Client& c : clients_) {
            if (c.service != kWms || subscription_[c.service][c.id] != slot) continue;
            Message m;
            m.service = kWms;
            m.client = c.id;
            m.id = 0x0001;
            // Transfer route: an acknowledgement is expected, format 6 (GSM/WCDMA).
            Bytes v{0};
            put32(v, transaction);
            v.push_back(6);
            put16(v, pdu.size());
            v.insert(v.end(), pdu.begin(), pdu.end());
            tlv(m.tlvs, 0x11, v);
            tlv(m.tlvs, 0x12, {1});  // GSM/WCDMA
            out.push_back({c.channel, m});
            waiting_.insert({slot, transaction});
            break;  // one is to store it
        }
        return out;
    }

    // The control service releases clients.
    void release(uint8_t service, uint8_t client) {
        std::erase_if(clients_, [&](const Client& c) { return c.service == service && c.id == client; });
        subscription_[service][client] = 0;
    }
    void releaseAll() {
        clients_.clear();
        for (auto& service : subscription_)
            for (auto& s : service) s = 0;
    }

  private:
    static constexpr uint16_t kQmiGeneral = 3;  // "internal"
    static constexpr uint16_t kQmiIncorrectPin = 12, kQmiDeviceInUse = 23, kQmiPinBlocked = 35,
                              kQmiPinAlwaysBlocked = 36;
    struct Tries {
        int pin = -1, puk = -1;  // -1: not said by the HAL
    };
    static constexpr uint8_t kGone = 0xff;
    enum What { kAll, kServing, kStrength };
    struct Client {
        int channel;
        uint8_t service, id;
        What what;
        bool operator<(const Client& o) const {
            return std::tie(channel, service, id, what) < std::tie(o.channel, o.service, o.id, o.what);
        }
    };

    void tell(int channel, const Message& m, What what, bool on) {
        const Client c{channel, m.service, m.client, what};
        if (on)
            clients_.insert(c);
        else
            clients_.erase(c);
    }

    // "Bind subscription": 0 is the first slot.
    void bind(const Message& request, Message& r) {
        const Bytes value = find(request.tlvs, 0x01);
        if (value.empty() || value[0] >= kSlots) return result(r.tlvs, kQmiInvalidArgument);
        subscription_[request.service][request.client] = value[0];
        result(r.tlvs);
    }

    // ---- NAS ----

    static uint8_t interfaceOf(int rat) {
        switch (rat) {
            case 1: case 2: case 16: return 0x04;  // GSM
            case 3: case 9: case 10: case 11: case 15: case 17: return 0x05;  // UMTS
            case 14: case 19: return 0x08;  // LTE
            case 20: return 0x0c;           // NR
            default: return 0;
        }
    }

    static void serving(const Slot& s, Bytes& b) {
        const bool in = s.present && s.registered;
        tlv(b, 0x01,
            {static_cast<uint8_t>(in ? 1 : 0), static_cast<uint8_t>(in ? 1 : 2),
             static_cast<uint8_t>(in && s.data ? 1 : 2), static_cast<uint8_t>(in ? 2 : 0), 1,
             in ? interfaceOf(s.rat) : static_cast<uint8_t>(0)});
        tlv(b, 0x10, {static_cast<uint8_t>(in && s.roaming ? 0 : 1)});
        if (in && s.mcc) {
            Bytes plmn;
            put16(plmn, s.mcc);
            put16(plmn, s.mnc);
            const std::string name = s.carrier.substr(0, 200);
            plmn.push_back(name.size());
            plmn.insert(plmn.end(), name.begin(), name.end());
            tlv(b, 0x12, plmn);
        }
    }

    static void signal(const Slot& s, Bytes& b) {
        if (!s.present || !s.registered) return;
        const uint8_t radio = interfaceOf(s.rat);
        const uint8_t rssi = static_cast<uint8_t>(static_cast<int8_t>(s.rssi));
        if (radio == 0x04 && s.rssi) {
            tlv(b, 0x12, {rssi});
        } else if (radio == 0x05 && s.rssi) {
            tlv(b, 0x13, {rssi, 0, 0});
        } else if (radio == 0x08 && s.rsrp) {
            Bytes v{rssi, static_cast<uint8_t>(static_cast<int8_t>(s.rsrq))};
            put16(v, static_cast<uint16_t>(static_cast<int16_t>(s.rsrp)));
            put16(v, 0);
            tlv(b, 0x14, v);
        } else if (radio == 0x0c && s.rsrp) {
            Bytes v;
            put16(v, static_cast<uint16_t>(static_cast<int16_t>(s.rsrp)));
            put16(v, 0);
            tlv(b, 0x17, v);
        }
    }

    void network(int channel, const Message& request, const Slot& s, Message& r) {
        switch (request.id) {
            case 0x0003: {  // register indications
                for (auto [type, what] : {std::pair{0x13, kServing}, std::pair{0x19, kStrength}}) {
                    const Bytes v = find(request.tlvs, type);
                    if (!v.empty()) tell(channel, request, what, v[0] != 0);
                }
                result(r.tlvs);
                break;
            }
            case 0x0024:  // get serving system
                result(r.tlvs);
                serving(s, r.tlvs);
                break;
            case 0x004f:  // get signal info
                result(r.tlvs);
                signal(s, r.tlvs);
                break;
            case 0x0045: bind(request, r); break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
    }

    // ---- UIM ----

    // Empty while the HAL has not said what is in a slot.
    void cardStatus(const Phone& phone, Bytes& b) const {
        for (const Slot& s : phone.slots)
            if (!s.known || (s.present && s.apps.empty())) return;
        Bytes v;
        // The applications the two lines are, as slot and number: GW and 1x of each.
        for (int i = 0; i < kSlots; i++) {
            const Slot& s = phone.slots[i];
            for (int app : {s.gsmApp, s.cdmaApp})
                put16(v, s.present && app >= 0 && app < static_cast<int>(s.apps.size())
                                 ? i << 8 | app
                                 : 0xffff);
        }
        v.push_back(kSlots);
        for (int i = 0; i < kSlots; i++) {
            const Slot& s = phone.slots[i];
            if (!s.present) {
                v.insert(v.end(), {0, 0, 0, 0, 0, 0});  // absent
                continue;
            }
            // Present; the universal PIN, its and its PUK's tries; no error. The HAL says how
            // many are left only when one is made: until then, a new card's (3 and 10).
            const auto universal = left(i, 0, s.universalPin);
            v.insert(v.end(), {1, s.universalPin, universal.first, universal.second, 0,
                               static_cast<uint8_t>(s.apps.size())});
            for (const App& app : s.apps) {
                // QMI's "ready" is 7 where the HAL's is 5; the others are the same.
                const bool ready = app.state == 5;
                v.insert(v.end(), {app.type, static_cast<uint8_t>(ready ? 7 : app.state),
                                   static_cast<uint8_t>(ready ? 2 : 0), 0, 0, 0,
                                   static_cast<uint8_t>(app.aid.size())});
                v.insert(v.end(), app.aid.begin(), app.aid.end());
                const auto one = left(i, 0, app.pin1), two = left(i, 1, app.pin2);
                v.insert(v.end(), {static_cast<uint8_t>(app.pin1Replaced), app.pin1, one.first,
                                   one.second, app.pin2, two.first, two.second});
            }
        }
        tlv(b, 0x10, v);
    }

    static std::string hex(const uint8_t* p, size_t n) {
        std::string out;
        for (size_t i = 0; i < n; i++) {
            out += "0123456789ABCDEF"[p[i] >> 4];
            out += "0123456789ABCDEF"[p[i] & 15];
        }
        return out;
    }

    // The session TLV: whose application. 0 to 3 are the lines' (GW, 1x, of slot 1 then 2),
    // 4 and 5 an application of slot 1 or 2, 6 and 7 the card itself. `aid` is in hex, and
    // empty for the card itself unless `line` asks for the line's then.
    static bool session(const Message& request, const Phone& phone, bool line, int* slot,
                        std::string* aidOut) {
        const Bytes v = find(request.tlvs, 0x01);
        if (v.size() < 2 || v.size() != 2u + v[1] || v[0] > 7) return false;
        const uint8_t type = v[0];
        *slot = type < 4 ? type / 2 : type % 2;
        const Slot& s = phone.slots[*slot];
        if (!s.present) return false;
        std::vector<uint8_t> aid;
        if (type < 6) aid.assign(v.begin() + 2, v.end());
        const int app = type < 4 ? (type % 2 ? s.cdmaApp : s.gsmApp) : line ? s.gsmApp : -1;
        if (aid.empty() && app >= 0 && app < static_cast<int>(s.apps.size())) aid = s.apps[app].aid;
        *aidOut = hex(aid.data(), aid.size());
        return true;
    }

    // Read transparent, read record, get file attributes: the session (whose application) and
    // the file, then what of it.
    static bool fileRequest(const Message& request, const Phone& phone, Action* action) {
        const Bytes file = find(request.tlvs, 0x02);
        if (file.size() < 3 || file.size() != 3u + file[2] || file[2] % 2) return false;
        int slot;
        std::string aid;
        if (!session(request, phone, false, &slot, &aid)) return false;
        FileRequest& f = action->file;
        f = {};
        f.io.aid = aid;
        f.io.file = get16(&file[0]);
        // QMI's path has each directory's low byte first; the HAL's is as it is written.
        for (size_t i = 3; i + 1 < file.size(); i += 2) {
            const uint8_t id[] = {file[i + 1], file[i]};
            f.io.path += hex(id, 2);
        }
        if (f.io.path.empty()) f.io.path = "3F00";
        const Bytes what = find(request.tlvs, 0x03);
        if (request.id == 0x0024) {
            f.what = FileRequest::kAttributes;
        } else {
            if (what.size() != 4) return false;
            f.what = request.id == 0x0020 ? FileRequest::kTransparent : FileRequest::kRecord;
            f.at = get16(&what[0]);
            f.length = get16(&what[2]);
        }
        action->slot = slot;
        action->kind = Action::kFile;
        return true;
    }

    static void fileTlvs(const FileRequest& request, const FileAnswer& a, Bytes& b) {
        if (!a.answered) return;
        tlv(b, 0x10, {a.sw1, a.sw2});
        if (!a.ok()) return;
        Bytes v;
        if (request.what == FileRequest::kAttributes) {
            put16(v, a.info.size);
            put16(v, a.info.id);
            v.push_back(a.info.type);
            put16(v, a.info.recordSize);
            put16(v, a.info.records);
            // Reading "always", the rest "never": what the card allows it says when asked.
            v.insert(v.end(), {0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0});
        }
        put16(v, a.data.size());
        v.insert(v.end(), a.data.begin(), a.data.end());
        tlv(b, 0x11, v);
    }

    // ---- PINs ----

    static bool digits(const std::string& s, size_t min, size_t max) {
        return s.size() >= min && s.size() <= max &&
               s.find_first_not_of("0123456789") == std::string::npos;
    }

    // Set protection (0x25), verify (0x26), unblock (0x27), change (0x28): TLV 2 is the PIN's
    // number (1, 2, or 3 for the universal one), for protection whether on, then the strings,
    // each with its length. Anything else than what a PIN can be never reaches the card.
    static bool pinRequest(const Message& request, const Phone& phone, Action* action) {
        const Bytes v = find(request.tlvs, 0x02);
        int slot;
        std::string aid;
        if (v.empty() || v[0] < 1 || v[0] > 3 || !session(request, phone, true, &slot, &aid))
            return false;
        PinRequest& p = action->pin;
        p = {};
        p.op = request.id == 0x0025   ? PinRequest::kProtect
               : request.id == 0x0026 ? PinRequest::kVerify
               : request.id == 0x0027 ? PinRequest::kUnblock
                                      : PinRequest::kChange;
        p.number = v[0] == 2 ? 2 : 1;
        p.aid = aid;
        size_t at = 1;
        if (p.op == PinRequest::kProtect) {
            if (v.size() < 2 || v[1] > 1) return false;
            p.enable = v[1] != 0;
            at = 2;
        }
        auto take = [&](std::string* out) {
            if (at >= v.size() || at + 1 + v[at] > v.size()) return false;
            out->assign(v.begin() + at + 1, v.begin() + at + 1 + v[at]);
            at += 1 + v[at];
            return true;
        };
        const bool two = p.op == PinRequest::kUnblock || p.op == PinRequest::kChange;
        if (!take(&p.value) || (two && !take(&p.newValue)) || at != v.size()) return false;
        if (p.op == PinRequest::kUnblock ? !digits(p.value, 8, 8) : !digits(p.value, 4, 8))
            return false;
        if (two && !digits(p.newValue, 4, 8)) return false;
        action->slot = slot;
        action->kind = Action::kPin;
        return true;
    }

    // Tries left of a PIN and of its PUK, as the card status has them.
    std::pair<uint8_t, uint8_t> left(int slot, int which, uint8_t state) const {
        const Tries& t = tries_[slot][which];
        uint8_t pin = t.pin < 0 ? 3 : t.pin, puk = t.puk < 0 ? 10 : t.puk;
        if (state == 4) pin = 0;        // blocked
        if (state == 5) pin = puk = 0;  // for good
        return {pin, puk};
    }

    void pinDone(const Action& action, const PinResult& p, Bytes& b) {
        busy_[action.slot] = false;
        Tries& t = tries_[action.slot][action.pin.number - 1];
        const bool unblock = action.pin.op == PinRequest::kUnblock;
        int& count = unblock ? t.puk : t.pin;
        const int retries = p.answered && p.retries >= 0 && p.retries < 0xff ? p.retries : -1;
        uint16_t error = kQmiGeneral;
        // Only a wrong PIN or PUK says something of the tries: with another error, or none at
        // all, some radios give 0.
        const bool wrong = p.error == 3 || p.error == 5;
        if (!p.answered) {
            count = -1;  // a try may have been made
        } else if (p.error == 0) {
            count = -1;  // the card starts counting anew
            if (unblock) t.pin = -1;
            error = 0;
        } else {
            count = wrong ? retries : -1;
            if (p.error == 3 /* PASSWORD_INCORRECT */)
                error = retries ? kQmiIncorrectPin : unblock ? kQmiPinAlwaysBlocked : kQmiPinBlocked;
            else if (p.error == 5 /* SIM_PUK2 */)
                error = kQmiPinBlocked;
        }
        result(b, error);
        // Only what the HAL said; the other count as far as it is known.
        if (retries >= 0 && (wrong || (!p.error && retries))) {
            const uint8_t pin = unblock ? (t.pin < 0 ? (p.error ? 0 : 3) : t.pin) : retries;
            const uint8_t puk = unblock ? retries : (t.puk < 0 ? 10 : t.puk);
            tlv(b, 0x10, {pin, puk});
        }
    }

    void card(int channel, const Message& request, const Phone& phone, Message& r, Action* action) {
        switch (request.id) {
            case 0x002e: {  // register events
                const Bytes mask = find(request.tlvs, 0x01);
                if (mask.size() != 4) return result(r.tlvs, kQmiInvalidArgument);
                tell(channel, request, kAll, mask[0] & 1);  // card status
                result(r.tlvs);
                tlv(r.tlvs, 0x10, mask);
                break;
            }
            case 0x002f: {  // get card status
                Bytes status;
                cardStatus(phone, status);
                if (status.empty()) return result(r.tlvs, kQmiInvalidCommand);
                result(r.tlvs);
                r.tlvs.insert(r.tlvs.end(), status.begin(), status.end());
                break;
            }
            case 0x0020:  // read transparent
            case 0x0021:  // read record
            case 0x0024:  // get file attributes
                if (!fileRequest(request, phone, action)) result(r.tlvs, kQmiInvalidArgument);
                break;
            case 0x0025:  // set PIN protection
            case 0x0026:  // verify PIN
            case 0x0027:  // unblock PIN
            case 0x0028:  // change PIN
                if (!pinRequest(request, phone, action)) return result(r.tlvs, kQmiInvalidArgument);
                // One at a time: each is a try the card counts.
                if (busy_[action->slot]) {
                    action->kind = Action::kNone;
                    return result(r.tlvs, kQmiDeviceInUse);
                }
                busy_[action->slot] = true;
                break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
    }

    // ---- WMS ----

    void messages(int channel, const Message& request, Message& r, Action* action) {
        switch (request.id) {
            case 0x0001: {  // set event report
                const Bytes v = find(request.tlvs, 0x10);
                if (!v.empty()) tell(channel, request, kAll, v[0] != 0);
                result(r.tlvs);
                break;
            }
            case 0x0020: {  // raw send
                const Bytes v = find(request.tlvs, 0x01);  // format, length, the PDU
                if (v.size() < 4 || v[0] != 6 || get16(&v[1]) + 3u != v.size())
                    return result(r.tlvs, kQmiInvalidArgument);
                action->kind = Action::kSendSms;
                action->pdu.assign(v.begin() + 3, v.end());
                break;
            }
            case 0x0037: {  // send ack: transaction, protocol, success
                const Bytes v = find(request.tlvs, 0x01);
                if (v.size() != 6) return result(r.tlvs, kQmiInvalidArgument);
                const uint32_t transaction = get16(&v[0]) | static_cast<uint32_t>(get16(&v[2])) << 16;
                if (!waiting_.erase({action->slot, transaction}))
                    return result(r.tlvs, kQmiInvalidArgument);
                action->kind = Action::kAckSms;
                action->stored = v[5] != 0;
                break;
            }
            case 0x004c: bind(request, r); break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
    }

    // ---- Voice ----

    static void callList(const std::vector<Call>& calls, uint8_t infoType, uint8_t numberType,
                         Bytes& b) {
        Bytes info{static_cast<uint8_t>(calls.size())};
        Bytes numbers{0};
        for (const Call& c : calls) {
            // QMI: 2 incoming, 3 in conversation, 4 proceeding, 5 alerting, 6 on hold,
            // 7 waiting, 9 ended.
            static constexpr uint8_t kStates[] = {3, 6, 4, 5, 2, 7};
            const uint8_t state = c.state < 6 ? kStates[c.state] : 9;
            // id, state, type (voice), direction, mode (GSM), multiparty, ALS.
            info.insert(info.end(), {c.index, state, 0,
                                     static_cast<uint8_t>(c.incoming ? 2 : 1), 2, 0, 0});
            if (c.number.empty() || c.number.size() > 80) continue;
            numbers[0]++;
            numbers.insert(numbers.end(), {c.index, 0 /* may be shown */,
                                           static_cast<uint8_t>(c.number.size())});
            numbers.insert(numbers.end(), c.number.begin(), c.number.end());
        }
        tlv(b, infoType, info);
        if (numbers[0]) tlv(b, numberType, numbers);
    }

    void voice(int channel, const Message& request, const Slot& s, Message& r, Action* action) {
        const Bytes first = find(request.tlvs, 0x01);
        switch (request.id) {
            case 0x0003:  // indication register
                tell(channel, request, kAll, true);
                result(r.tlvs);
                break;
            case 0x0020:  // dial
                // Without a card only emergency calls could go out, with no sound: not from here.
                if (!s.present || first.empty() || first.size() > 80)
                    return result(r.tlvs, s.present ? kQmiInvalidArgument : kQmiInvalidCommand);
                action->kind = Action::kDial;
                action->number.assign(first.begin(), first.end());
                break;
            case 0x0021:  // end
            case 0x0022:  // answer
                if (first.size() != 1) return result(r.tlvs, kQmiInvalidArgument);
                action->kind = request.id == 0x0021 ? Action::kHangup : Action::kAnswer;
                action->index = first[0];
                break;
            case 0x002f:  // get all call info
                result(r.tlvs);
                if (!s.calls.empty()) callList(s.calls, 0x10, 0x11, r.tlvs);
                break;
            case 0x0044: bind(request, r); break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
    }

    std::set<Client> clients_;
    std::set<std::pair<int, uint32_t>> waiting_;  // messages iOS has yet to acknowledge
    uint32_t transaction_ = 0;
    Tries tries_[kSlots][2];
    bool busy_[kSlots] = {};
    uint8_t subscription_[256][256] = {};
};

}  // namespace igsi::modem
