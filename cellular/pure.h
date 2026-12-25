// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of igsi-cellular that need no phone (pure_test.cpp): what iOS is told of a SIM
// card, and the APN for it.
#pragma once
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace igsi::cellular {

// ---- the status bar (iDroid's kernel/cellular.h) ----

constexpr int kSims = 2;
constexpr uint8_t kStatusNone = 0, kStatusNoService = 2, kStatusConnected = 5;

struct Sim {
    uint8_t status;
    uint8_t bars;  // 0 to 4
    uint8_t type;  // the network's name in iOS's numbers
    char carrier[61];
};
struct Record {
    uint32_t magic;
    Sim sims[kSims];
};
static_assert(sizeof(Record) == 132);

// iOS's number for the network's name, from the HAL's RadioTechnology (CellularMapping.java
// does this from Android's numbers). NR without LTE under it is all that is called 5G here.
inline uint8_t networkType(int rat) {
    switch (rat) {
        case 1: case 16: return 2;       // GPRS, GSM
        case 2: return 3;                // EDGE
        case 4: case 5: case 6: return 1;  // IS95, 1xRTT
        case 3: case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 15: case 17:
            return 4;                    // UMTS, EVDO, HSPA, eHRPD, HSPA+, TD-SCDMA: 3G
        case 14: return 6;               // LTE
        case 19: return 9;               // LTE_CA: LTE+
        case 20: return 10;              // NR: 5G
        default: return 0;               // unknown, IWLAN
    }
}

// The HAL's signal readings: INT_MAX (or 99, 255 where said) is "not known".
struct Signal {
    int gsm = 99;          // ASU, 0 to 31
    int cdma = INT_MAX;    // -dBm
    int wcdma = 255;       // RSCP, 0 to 96: dBm + 120
    int tdscdma = 255;     // the same
    int lte = INT_MAX;     // RSRP, -dBm
    int nr = INT_MAX;      // SS-RSRP, -dBm
};

// 0 to 4 bars at Android's default thresholds, from the reading of the network in use, else
// from any there is.
inline uint8_t bars(int rat, const Signal& s) {
    auto count = [](int dbm, int a, int b, int c, int d) {
        return static_cast<uint8_t>((dbm >= a) + (dbm >= b) + (dbm >= c) + (dbm >= d));
    };
    const bool haveNr = s.nr > 0 && s.nr < 200, haveLte = s.lte > 0 && s.lte < 200;
    const bool haveW = s.wcdma >= 0 && s.wcdma <= 96, haveT = s.tdscdma >= 0 && s.tdscdma <= 96;
    const bool haveG = s.gsm >= 0 && s.gsm <= 31, haveC = s.cdma > 0 && s.cdma < 200;
    const uint8_t type = networkType(rat);
    const bool gsm = type == 2 || type == 3, cdma = type == 1;
    if (haveNr && (rat == 20 || !haveLte)) return count(-s.nr, -110, -90, -80, -65);
    if (haveLte && !gsm && !cdma && type != 4) return count(-s.lte, -128, -118, -108, -98);
    if (haveW && !gsm && !cdma) return count(s.wcdma - 120, -115, -105, -95, -85);
    if (haveT && !gsm && !cdma) return count(s.tdscdma - 120, -114, -106, -98, -90);
    if (haveG && !cdma) return count(2 * s.gsm - 113, -107, -103, -97, -89);
    if (haveC) return count(-s.cdma, -100, -95, -85, -75);
    if (haveLte) return count(-s.lte, -128, -118, -108, -98);
    return 0;
}

// The strengths iOS's modem is told, from what a HAL read; asu 0 to 31, 99: not known.
struct Readings {
    Signal signal;
    int rsrq = INT_MAX;  // LTE's RSRQ, -dB
    int gsmAsu = 99, wcdmaAsu = 99, lteAsu = 99;
};

// dBm, dBm, dB; 0 stays where not known.
inline void strengths(int rat, const Readings& r, int* rssi, int* rsrp, int* rsrq) {
    const bool nr = r.signal.nr > 0 && r.signal.nr < 200 && rat == 20;
    const int power = nr ? r.signal.nr : r.signal.lte;
    if (power > 0 && power < 200) *rsrp = -power;
    if (r.rsrq > 0 && r.rsrq < 40) *rsrq = -r.rsrq;
    const int asu = rat == 14 || rat == 19              ? r.lteAsu
                    : rat == 1 || rat == 2 || rat == 16 ? r.gsmAsu
                                                        : r.wcdmaAsu;
    if (asu >= 0 && asu <= 31) *rssi = 2 * asu - 113;
}

// The HAL's AccessNetwork for a data call, from the RadioTechnology registered on.
inline int accessNetwork(int rat) {
    switch (rat) {
        case 20: return 6;                  // NGRAN
        case 14: case 19: return 3;         // EUTRAN
        case 1: case 2: case 16: return 1;  // GERAN
        default: return 2;                  // UTRAN
    }
}

// The card for mobile data, -1 for none: the one chosen (persist.igsi.cellular.slot, 1 or 2),
// else the first one there is.
inline int dataSlot(const bool (&present)[kSims], int chosen) {
    if (chosen >= 1 && chosen <= kSims) return present[chosen - 1] ? chosen - 1 : -1;
    // Where none is chosen, the first one there is, as an iPhone has a line for data from the start.
    for (int i = 0; i < kSims; i++)
        if (present[i]) return i;
    return -1;
}

// The SIM for mobile data, -1 for none: that of the connection iOS has open, else the one the
// property names, else iOS's data line, else the first card there is.
inline int wantedSlot(const bool (&present)[kSims], int chosen, bool held, int heldSlot, int line) {
    if (held) return heldSlot;
    if (chosen >= 1 && chosen <= kSims) return dataSlot(present, chosen);
    if (line >= 0 && line < kSims) return present[line] ? line : -1;
    return dataSlot(present, 0);
}

// Whether there may be a data call. iOS's switch (empty: it has not said, and it is on) and its
// Data Roaming: a connection iOS asked for while roaming says it is on, as the property does.
inline bool dataAllowed(std::optional<bool> enabled, bool held, bool askedRoaming,
                        bool roamingProperty, bool roaming) {
    if (enabled == false) return false;
    return !roaming || roamingProperty || (held && askedRoaming);
}

// The name in UTF-8 with a NUL after it, cut between characters where it is too long.
inline void putCarrier(const std::string& name, char (&out)[61]) {
    size_t end = name.size() < 60 ? name.size() : 60;
    while (end < name.size() && end > 0 && (name[end] & 0xc0) == 0x80) end--;
    memset(out, 0, sizeof(out));
    memcpy(out, name.data(), end);
}

// ---- a call ----

// Whether a call in this state (the HAL's CallState, modem/phone.h) has sound: active, held,
// dialing and alerting, whose ringing tone the network sends. Not one that only rings here: iOS
// plays its own ringtone.
inline bool callHasSound(int state) { return state >= 0 && state <= 3; }

// ---- a data call ----

struct DataCall {
    int cid = -1;
    std::string ifname, address, gateway;
    int prefix = 32;
    int mtu = 0;
    std::vector<std::string> dns;
};

// The lists of HIDL radio 1.0: one string, with spaces between.
inline std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    for (size_t from = 0; (from = s.find_first_not_of(' ', from)) != std::string::npos;) {
        const size_t to = s.find(' ', from);
        out.push_back(s.substr(from, to - from));
        from = to;
    }
    return out;
}

// The IPv4 address ("A.B.C.D/N"), gateway and DNS servers of the HAL's lists. False: no address.
inline bool setAddresses(const std::vector<std::string>& addresses,
                         const std::vector<std::string>& gateways,
                         const std::vector<std::string>& dnses, DataCall* out) {
    auto v4 = [](const std::string& a) { return a.find(':') == std::string::npos; };
    for (const auto& a : addresses) {
        if (!v4(a)) continue;
        const size_t slash = a.find('/');
        out->address = a.substr(0, slash);
        if (slash != std::string::npos) out->prefix = atoi(a.c_str() + slash + 1);
        break;
    }
    for (const auto& g : gateways) {
        if (v4(g) && g != "0.0.0.0") {
            out->gateway = g.substr(0, g.find('/'));
            break;
        }
    }
    for (const auto& d : dnses) {
        if (v4(d) && d != "0.0.0.0") out->dns.push_back(d);
    }
    return !out->address.empty();
}

// ---- APNs (/product/etc/apns-conf.xml) ----

struct Apn {
    std::string apn, user, password;
    int auth = 0;        // ApnAuthType: 0 none, 1 PAP, 2 CHAP, 3 either
    bool ipv6 = false;   // IPV4V6 rather than IP
};

inline bool sameApn(const Apn& a, const Apn& b) {
    return a.apn == b.apn && a.user == b.user && a.password == b.password && a.auth == b.auth;
}

using Attributes = std::map<std::string, std::string>;

inline std::string unescape(const std::string& s) {
    static const char* const kNames[] = {"&amp;", "&lt;", "&gt;", "&quot;", "&apos;"};
    static const char kChars[] = "&<>\"'";
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        for (int n = 0; c == '&' && n < 5; n++) {
            if (s.compare(i, strlen(kNames[n]), kNames[n]) == 0) {
                c = kChars[n];
                i += strlen(kNames[n]) - 1;
                break;
            }
        }
        out += c;
    }
    return out;
}

// The attributes of every <apn .../> of the file.
inline std::vector<Attributes> parseApns(std::string xml) {
    for (size_t from; (from = xml.find("<!--")) != std::string::npos;) {
        const size_t to = xml.find("-->", from + 4);
        xml.erase(from, to == std::string::npos ? to : to + 3 - from);
    }
    std::vector<Attributes> out;
    size_t at = 0;
    while ((at = xml.find("<apn", at)) != std::string::npos) {
        at += 4;
        if (at >= xml.size() || !isspace(static_cast<unsigned char>(xml[at]))) continue;  // <apns
        Attributes a;
        while (true) {
            while (at < xml.size() && isspace(static_cast<unsigned char>(xml[at]))) at++;
            const size_t equals = xml.find('=', at);
            if (at >= xml.size() || xml[at] == '/' || xml[at] == '>' || equals == std::string::npos ||
                equals + 1 >= xml.size() || xml[equals + 1] != '"')
                break;
            const size_t end = xml.find('"', equals + 2);
            if (end == std::string::npos) break;
            std::string name = xml.substr(at, equals - at);
            while (!name.empty() && isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
            a[name] = unescape(xml.substr(equals + 2, end - equals - 2));
            at = end + 1;
        }
        out.push_back(std::move(a));
    }
    return out;
}

// The APN for Internet access of the SIM card whose number starts with `plmn` (MCC and MNC).
// An MVNO's own entries (told apart by more than the number) are not taken.
inline bool selectApn(const std::vector<Attributes>& all, const std::string& plmn, Apn* out) {
    const Attributes* best = nullptr;
    int bestScore = -1;
    for (const Attributes& a : all) {
        auto get = [&a](const char* key) {
            auto it = a.find(key);
            return it == a.end() ? std::string() : it->second;
        };
        const std::string network = get("mcc") + get("mnc"), types = "," + get("type") + ",";
        if (network.size() < 5 || plmn.compare(0, network.size(), network) != 0) continue;
        if (get("apn").empty() || !get("mvno_type").empty() || get("carrier_enabled") == "false")
            continue;
        if (types != ",," && types.find(",default,") == std::string::npos &&
            types.find(",*,") == std::string::npos)
            continue;
        if (get("protocol") == "IPV6") continue;  // iOS's side is told IPv4 only
        const int score = static_cast<int>(network.size()) * 2 + get("carrier_id").empty();
        if (score > bestScore) {
            best = &a;
            bestScore = score;
        }
    }
    if (!best) return false;
    auto get = [best](const char* key) {
        auto it = best->find(key);
        return it == best->end() ? std::string() : it->second;
    };
    out->apn = get("apn");
    out->user = get("user");
    out->password = get("password");
    const std::string auth = get("authtype");
    out->auth = auth.size() == 1 && auth[0] >= '0' && auth[0] <= '3' ? auth[0] - '0'
                : out->user.empty()                                  ? 0
                                                                     : 3;
    out->ipv6 = get("protocol") == "IPV4V6";
    return true;
}

}  // namespace igsi::cellular
