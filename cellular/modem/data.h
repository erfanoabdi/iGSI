// SPDX-License-Identifier: GPL-3.0-or-later
// QMI's data services, WDS and DSD: what iOS's cellular data settings come to. The Cellular Data
// switch is WDS 0x5566, the data line 0x5569, and a connection, with its APN, is Start Network;
// all as iOS 27.2's
// libCommCenterMCommandDrivers sends them. Other TLVs as libqmi documents them. Pure:
// modem/qmux_test.cpp.
//
// The connection itself is the radio's and reaches iOS as Android's network (../main.cpp): here
// is only what iOS wants of it (DataWish) and what it is told (Phone::data).
//
// APNs and their passwords go through here: nothing of them is ever logged.
#pragma once
#include <ctype.h>

#include <map>

#include "phone.h"
#include "qmux.h"

namespace igsi::modem {

// A message for a client: a response, or with `indication` one of its own.
struct Told {
    int channel = 0;
    Message message;
    bool indication = false;
};

class DataService {
  public:
    static bool handles(uint8_t service) { return service == kWds || service == kDsd; }

    // False: a connection is asked for, and answered by changed() when the radio has said.
    // `more` gets what else is to be said.
    bool answer(int channel, const Message& request, const Phone& phone, Message* out,
                std::vector<Told>* more) {
        Message r = request;
        r.tlvs.clear();
        bool now = true;
        Client& c = clients_[{request.service, request.client}];
        c.channel = channel;
        if (request.service == kDsd)
            system(request, phone, c, r);
        else
            now = wds(request, phone, c, r, more);
        if (now) *out = r;
        return now;
    }

    std::vector<Told> changed(const Phone& before, const Phone& after) {
        std::vector<Told> out;
        const DataLink& link = after.data;
        for (auto it = holds_.begin(); it != holds_.end();) {
            Hold& h = *it;
            const bool up = link.up && link.slot == h.slot;
            if (!h.connected) {
                if (link.seq < h.seq) {
                    ++it;
                    continue;
                }
                Message r = h.request;
                r.tlvs.clear();
                if (up) {
                    result(r.tlvs);
                    Bytes handle;
                    le32(handle, h.handle);
                    tlv(r.tlvs, 0x01, handle);
                    out.push_back({h.channel, r, false});
                    out.push_back(status(h, true));
                    h.connected = true;
                    ++it;
                } else {
                    refused(r.tlvs, kCallManager, 0);
                    out.push_back({h.channel, r, false});
                    it = holds_.erase(it);
                }
            } else if (!up) {
                out.push_back(status(h, false));
                it = holds_.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& [key, c] : clients_) {
            if (key.first != kDsd || !c.watching) continue;
            const Bytes is = available(after);
            if (is == available(before)) continue;
            Message m;
            m.service = kDsd;
            m.client = key.second;
            m.id = 0x0026;
            m.tlvs = is;
            out.push_back({c.channel, m, true});
        }
        return out;
    }

    // The control service releases clients, and with them what they had open.
    void release(uint8_t service, uint8_t client) {
        clients_.erase({service, client});
        if (service == kWds) std::erase_if(holds_, [&](const Hold& h) { return h.client == client; });
    }
    void releaseAll() {
        clients_.clear();
        holds_.clear();
        profiles_.clear();  // CommCenter starts over, and makes them anew
    }

    DataWish wish() const {
        DataWish w = wish_;  // the switches, the line and the count
        if (holds_.empty()) return w;
        const Hold& newest = holds_.back();
        w.held = true;
        w.slot = newest.slot;
        w.roaming = newest.roaming;
        w.apn = newest.apn;
        return w;
    }

  private:
    static constexpr uint16_t kInvalidHandle = 9, kInvalidProfile = 10, kCallFailed = 14,
                              kOutOfCall = 15, kNoEffect = 26;
    // Types of a verbose call end reason.
    static constexpr uint16_t kCallManager = 3, kSessionManagement = 6;
    struct Client {
        int channel = 0;
        int slot = 0;
        uint8_t family = 4;
        bool watching = false;
    };
    struct Hold {
        uint32_t handle, seq;
        int channel;
        uint8_t client;
        int slot;
        bool roaming;
        IosApn apn;
        Message request;
        bool connected = false;
    };
    struct Profile {
        std::string name;
        uint8_t pdp = 0;
        uint64_t types = 0;  // QMI's APN types; 1: the Internet's (default), 0: not said
        IosApn apn;
    };

    static void le32(Bytes& b, uint32_t v) {
        put16(b, v & 0xffff);
        put16(b, v >> 16);
    }
    static std::string text(const Bytes& b) { return std::string(b.begin(), b.end()); }

    static void refused(Bytes& b, uint16_t type, uint16_t reason) {
        result(b, kCallFailed);
        tlv(b, 0x10, {1, 0});  // call end reason: unspecified
        Bytes v;
        put16(v, type);
        put16(v, reason);
        tlv(b, 0x11, v);
    }

    static Told status(const Hold& h, bool connected) {
        Message m;
        m.service = kWds;
        m.client = h.client;
        m.id = 0x0022;
        tlv(m.tlvs, 0x01, {static_cast<uint8_t>(connected ? 2 : 1), 0});
        tlv(m.tlvs, 0x12, {4});
        return {h.channel, m, true};
    }

    // Other than the Internet's connection: there is no IMS here, and no emergency service.
    static bool special(const std::string& apn) {
        std::string name;
        for (char ch : apn.substr(0, apn.find('.'))) name += tolower(static_cast<unsigned char>(ch));
        return name == "ims" || name == "sos" || name == "xcap" || name == "emergency";
    }

    Hold* holdOf(uint8_t client) {
        for (Hold& h : holds_)
            if (h.client == client) return &h;
        return nullptr;
    }

    bool start(const Message& request, const Phone& phone, const Client& c, Message& r) {
        IosApn apn;
        bool internet = true;
        const Bytes index = find(request.tlvs, 0x31);
        if (index.size() == 1) {
            const auto it = profiles_.find(index[0]);
            if (it != profiles_.end()) {
                apn = it->second.apn;
                // MMS, voicemail and the like are not to become the phone's network.
                internet = !it->second.types || (it->second.types & 1);
            }
        }
        auto given = [&](uint8_t type, std::string* out) {
            const Bytes v = find(request.tlvs, type);
            if (!v.empty()) *out = text(v);
        };
        given(0x14, &apn.apn);
        given(0x17, &apn.user);
        given(0x18, &apn.password);
        const Bytes auth = find(request.tlvs, 0x16), family = find(request.tlvs, 0x19);
        if (auth.size() == 1) apn.auth = auth[0] & 3;
        const Slot& s = phone.slots[c.slot];
        if ((family.size() == 1 ? family[0] : c.family) == 6) {
            // The connection has an IPv4 address only: 3GPP's cause 50, "IPv4 only allowed".
            refused(r.tlvs, kSessionManagement, 50);
            return true;
        }
        if (holdOf(request.client)) {
            result(r.tlvs, kNoEffect);
            return true;
        }
        // One connection a phone: a second is only the same again.
        bool other = false;
        for (const Hold& h : holds_) other |= h.slot == c.slot && !(h.apn == apn);
        if (!internet || special(apn.apn) || other || !s.present || !s.data ||
            wish_.enabled[c.slot] == false) {
            refused(r.tlvs, kCallManager, 0);
            return true;
        }
        wish_.line = c.slot;
        holds_.push_back({++handle_, ++wish_.seq, c.channel, request.client, c.slot, s.roaming, apn,
                          request});
        return false;
    }

    static void settings(const DataLink& link, Bytes& b) {
        auto address = [&](uint8_t type, uint32_t v) {
            Bytes out;
            le32(out, v);
            tlv(b, type, out);
        };
        tlv(b, 0x11, {0});  // PDP type IPv4
        tlv(b, 0x14, Bytes(link.apn.begin(), link.apn.end()));
        if (!link.dns.empty()) address(0x15, link.dns[0]);
        if (link.dns.size() > 1) address(0x16, link.dns[1]);
        address(0x1e, link.address);
        if (link.gateway) address(0x20, link.gateway);
        address(0x21, link.prefix > 0 && link.prefix <= 32 ? ~0u << (32 - link.prefix) : 0);
        if (link.mtu > 0) address(0x29, link.mtu);
        tlv(b, 0x2b, {4});
    }

    bool wds(const Message& request, const Phone& phone, Client& c, Message& r, std::vector<Told>* more) {
        const Bytes first = find(request.tlvs, 0x01), ours = find(request.tlvs, 0x10);
        switch (request.id) {
            case 0x0000:  // reset
                c.family = 4;
                [[fallthrough]];
            case 0x0001:  // set event report
            case 0x0003:  // register indications
            case 0x00a2:  // bind mux data port: iOS has no interface of the modem's here
            case 0x5568:  // Apple's: whether the data line may be switched
            case 0x556a:  // Apple's: slicing
            case 0x556b:  // Apple's: the active slice
                result(r.tlvs);
                break;
            case 0x5566:  // Apple's: the Cellular Data switch
                if (ours.size() != 1) {
                    result(r.tlvs, kQmiInvalidArgument);
                    break;
                }
                wish_.enabled[c.slot] = ours[0] != 0;
                result(r.tlvs);
                break;
            case 0x5569:  // Apple's: the data line, as iOS's SIM slot (1 or 2)
                if (ours.size() == 1 && ours[0] >= 1 && ours[0] <= kSlots) wish_.line = ours[0] - 1;
                result(r.tlvs);
                break;
            case 0x00cd:  // delete all profiles
                // Refused: iOS then goes on at once, where after success it waits for an
                // indication whose layout is not known.
                profiles_.clear();
                result(r.tlvs, kQmiInvalidCommand);
                break;
            case 0x004d:  // set IP family
                if (first.size() != 1) {
                    result(r.tlvs, kQmiInvalidArgument);
                    break;
                }
                c.family = first[0];
                result(r.tlvs);
                break;
            case 0x00af:  // bind subscription: 1 or 2
                if (first.size() != 4 || first[0] < 1 || first[0] > kSlots) {
                    result(r.tlvs, kQmiInvalidArgument);
                    break;
                }
                c.slot = first[0] - 1;
                result(r.tlvs);
                break;
            case 0x0020: return start(request, phone, c, r);
            case 0x0021: {  // stop network
                Bytes handle;
                const Hold* mine = holdOf(request.client);
                if (mine) le32(handle, mine->handle);
                // A connection still being made: iOS has no handle of it to name.
                if (!mine || (mine->connected && handle != first)) {
                    result(r.tlvs, kInvalidHandle);
                    break;
                }
                const Hold h = *holdOf(request.client);
                std::erase_if(holds_, [&](const Hold& x) { return x.handle == h.handle; });
                if (h.connected) {
                    more->push_back(status(h, false));
                } else {
                    Message gone = h.request;
                    gone.tlvs.clear();
                    refused(gone.tlvs, kCallManager, 0);
                    more->push_back({h.channel, gone, false});
                }
                result(r.tlvs);
                break;
            }
            case 0x0022: {  // get packet service status
                const Hold* h = holdOf(request.client);
                result(r.tlvs);
                tlv(r.tlvs, 0x01, {static_cast<uint8_t>(h && h->connected ? 2 : 1)});
                break;
            }
            case 0x002d: {  // get current settings
                const Hold* h = holdOf(request.client);
                if (!h || !h->connected || !phone.data.up) {
                    result(r.tlvs, kOutOfCall);
                    break;
                }
                result(r.tlvs);
                settings(phone.data, r.tlvs);
                break;
            }
            case 0x0027:  // create profile
            case 0x0028:  // modify profile
            case 0x0029:  // delete profile
            case 0x002a:  // get profile list
            case 0x002b:  // get profile settings
                profile(request, first, r);
                break;
            default: result(r.tlvs, kQmiInvalidCommand);
        }
        return true;
    }

    // The profiles iOS keeps in the modem, for as long as this runs: it makes what it misses.
    // Type 0 is 3GPP.
    void profile(const Message& request, const Bytes& first, Message& r) {
        auto apply = [&](Profile& p) {
            auto given = [&](uint8_t type, std::string* out) {
                for (size_t i = 0; i + 3 <= request.tlvs.size(); i += 3 + get16(&request.tlvs[i + 1])) {
                    if (request.tlvs[i] != type) continue;
                    *out = text(find(request.tlvs, type));  // empty: cleared
                    break;
                }
            };
            given(0x10, &p.name);
            given(0x14, &p.apn.apn);
            given(0x1b, &p.apn.user);
            given(0x1c, &p.apn.password);
            const Bytes pdp = find(request.tlvs, 0x11), auth = find(request.tlvs, 0x1d);
            const Bytes types = find(request.tlvs, 0xdd);
            if (types.size() == 8) p.types = types[0];  // the low ones are enough
            if (pdp.size() == 1) p.pdp = pdp[0];
            if (auth.size() == 1) p.apn.auth = auth[0] & 3;
        };
        if (request.id == 0x002a) {
            result(r.tlvs);
            Bytes list{static_cast<uint8_t>(profiles_.size())};
            for (const auto& [index, p] : profiles_) {
                const std::string name = p.name.substr(0, 100);
                list.insert(list.end(), {0, index, static_cast<uint8_t>(name.size())});
                list.insert(list.end(), name.begin(), name.end());
            }
            tlv(r.tlvs, 0x01, list);
            return;
        }
        if (request.id == 0x0027) {
            uint8_t index = 1;
            while (index <= kProfiles && profiles_.count(index)) index++;
            if (index > kProfiles) return result(r.tlvs, kInvalidProfile);
            apply(profiles_[index]);
            result(r.tlvs);
            tlv(r.tlvs, 0x01, {0, index});
            return;
        }
        const auto it = first.size() == 2 ? profiles_.find(first[1]) : profiles_.end();
        if (it == profiles_.end()) return result(r.tlvs, kInvalidProfile);
        if (request.id == 0x0029) {
            profiles_.erase(it);
            return result(r.tlvs);
        }
        result(r.tlvs);
        if (request.id == 0x0028) return apply(it->second);
        const Profile& p = it->second;
        auto string = [&](uint8_t type, const std::string& s) { tlv(r.tlvs, type, Bytes(s.begin(), s.end())); };
        string(0x10, p.name);
        tlv(r.tlvs, 0x11, {p.pdp});
        string(0x14, p.apn.apn);
        string(0x1b, p.apn.user);
        string(0x1c, p.apn.password);
        tlv(r.tlvs, 0x1d, {static_cast<uint8_t>(p.apn.auth)});
    }

    // ---- DSD: which systems data can go over ----

    // TLV 0x10: how many, then technology (0 3GPP, 1 3GPP2), radio and service options of each.
    Bytes available(const Phone& phone) const {
        const Slot& s = phone.slots[!holds_.empty()          ? holds_.back().slot
                                    : wish_.line >= 0        ? wish_.line
                                    : phone.slots[0].present ? 0
                                                             : 1];
        uint32_t technology = 0, radio = 0;
        switch (s.rat) {
            case 1: case 2: case 16: radio = 2; break;                          // GERAN
            case 3: case 9: case 10: case 11: case 15: radio = 1; break;        // WCDMA
            case 17: radio = 4; break;                                          // TD-SCDMA
            case 14: case 19: radio = 3; break;                                 // LTE
            case 20: radio = 6; break;                                          // 5G
            case 6: technology = 1, radio = 101; break;                         // 1x
            case 7: case 8: case 12: technology = 1, radio = 102; break;        // EVDO
            case 13: technology = 1, radio = 103; break;                        // eHRPD
        }
        Bytes v{0};
        if (s.present && s.data && radio) {
            v[0] = 1;
            le32(v, technology);
            le32(v, radio);
            le32(v, 0);
            le32(v, 0);
        }
        Bytes b;
        tlv(b, 0x10, v);
        return b;
    }

    void system(const Message& request, const Phone& phone, Client& c, Message& r) {
        switch (request.id) {
            case 0x0024: {  // get system status
                result(r.tlvs);
                const Bytes v = available(phone);
                r.tlvs.insert(r.tlvs.end(), v.begin(), v.end());
                break;
            }
            case 0x0025: {  // system status change: register
                const Bytes v = find(request.tlvs, 0x11);
                c.watching = v.empty() || v[0] != 0;
                result(r.tlvs);
                break;
            }
            default: result(r.tlvs, kQmiInvalidCommand);
        }
    }

    static constexpr uint8_t kProfiles = 32;
    std::map<std::pair<uint8_t, uint8_t>, Client> clients_;
    std::vector<Hold> holds_;
    std::map<uint8_t, Profile> profiles_;
    DataWish wish_;
    uint32_t handle_ = 0;
};

}  // namespace igsi::modem
