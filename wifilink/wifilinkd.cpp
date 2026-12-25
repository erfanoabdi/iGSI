// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
// igsi-wifilink <socket>: tells iOS about Wi-Fi, as the app's WifiLink.java does where there
// is a framework. It asks igsi-wifi for the state and the nearby networks and speaks ikernel's
// Wi-Fi link (--wifi-socket; records as in iDroid's kernel/wifi.h).
//
// iOS's requests are a scan and a join; the join, with its password, needs an ikernel with
// patches/idroid/wifi-join.patch. Passwords are never logged.
//
// Runs as root, which igsi-wifi demands of its callers, and connects to ikernel as ikernel's
// user, which the link demands: both look at the effective user at the time of connect().

#define LOG_TAG "igsi-wifilink"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <log/log.h>

#include "../recovery/wifi/protocol.h"

using android::base::Split;
using android::base::unique_fd;

namespace {

constexpr uid_t kIdroidUid = 2900;
constexpr uint32_t kReportMagic = 0x46574449;   // 'IDWF'
constexpr uint32_t kScanMagic = 0x53574449;     // 'IDWS'
constexpr uint32_t kCommandMagic = 0x43574449;  // 'IDWC'
constexpr uint32_t kCmdScan = 1, kCmdJoin = 4;
constexpr size_t kMaxScanResults = 64;
// Where igsi-wifi does not tell a frequency, channel 6. It has to be 2.4 GHz: with all of the
// networks on a 5 GHz channel, iOS listed no other network.
constexpr uint32_t kFrequency = 2437;

enum Security : uint8_t { kSecUnknown, kSecOpen, kSecWep, kSecWpa2Psk, kSecWpa3Sae, kSecEap };

struct Report {
    uint32_t magic;
    uint32_t powered, associated;
    int32_t rssi;
    uint32_t frequency, linkSpeed;
    uint32_t address, mask, gateway;  // network order
    uint32_t ssidLength;
    uint8_t ssid[32];
    uint8_t bssid[6];
    uint8_t security, joinFailed;
    uint32_t carplayPeer, carplaySession;
};
static_assert(sizeof(Report) == 4 + 84);

struct ScanEntry {
    int32_t rssi;
    uint32_t frequency;
    uint16_t capability;
    uint8_t security, ssidLength;
    uint8_t ssid[32];
    uint8_t bssid[6];
    uint16_t ieLength;
    uint8_t ies[512];
};
static_assert(sizeof(ScanEntry) == 564);

struct Command {
    uint32_t magic, seq, op, arg;
};
static_assert(sizeof(Command) == 16);

// Follows a kCmdJoin command (kernel/wifi.h).
enum JoinKey : uint32_t { kJoinOpen, kJoinPassphrase, kJoinPmk };
struct JoinRequest {
    uint32_t kind, ssidLength, keyLength;
    uint8_t ssid[32];
    uint8_t key[64];
};
static_assert(sizeof(JoinRequest) == 108);

// Report::joinFailed, apple80211's association results.
constexpr uint8_t kJoinFailed = 2, kJoinWrongPassword = 15;

struct Network {
    std::string ssid;
    int dbm;
    uint8_t security;
};

int64_t nowMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ll + t.tv_nsec / 1000000;
}

unique_fd connectTo(const sockaddr_un& address, socklen_t length) {
    unique_fd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    const timeval timeout{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    if (connect(fd, reinterpret_cast<const sockaddr*>(&address), length) != 0) fd.reset();
    return fd;
}

// ---- igsi-wifi ----

std::string ask(const std::string& request) {
    sockaddr_un a{AF_UNIX, {}};
    memcpy(a.sun_path + 1, igsi::kSocket, strlen(igsi::kSocket));
    unique_fd fd = connectTo(a, offsetof(sockaddr_un, sun_path) + 1 + strlen(igsi::kSocket));
    std::string reply;
    const std::string line = request + "\n";
    // Anyone may take the name while igsi-wifi is not up.
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (fd.ok() && getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == 0 &&
        android::base::WriteFully(fd, line.data(), line.size())) {
        android::base::ReadFdToString(fd, &reply);
    }
    return reply;
}

uint8_t securityOf(const std::string& s) {
    if (s == "psk") return kSecWpa2Psk;
    if (s == "sae") return kSecWpa3Sae;
    if (s == "eap") return kSecEap;
    return kSecOpen;  // open, owe
}

// Empty when there was no answer at all, which is not "no networks".
bool listNetworks(std::vector<Network>* out) {
    const std::string reply = ask("LIST");
    if (reply.find("END") == std::string::npos) return false;
    out->clear();
    for (const auto& line : Split(reply, "\n")) {
        auto f = Split(line, "\t");
        if (f.size() < 5 || f[0] != "NET") continue;
        const std::string ssid = igsi::fromHex(f[4]);
        if (ssid.empty() || ssid.size() > 32) continue;
        out->push_back({ssid, atoi(f[1].c_str()), securityOf(f[2])});
    }
    std::sort(out->begin(), out->end(),
              [](const Network& a, const Network& b) { return a.dbm > b.dbm; });
    return true;
}

// ---- what iOS is told ----

// "aa:bb:cc:dd:ee:ff"; out is left alone if it is not one.
bool parseBssid(const std::string& s, uint8_t* out) {
    unsigned b[6];
    if (sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6)
        return false;
    for (int i = 0; i < 6; i++) out[i] = b[i];
    return true;
}

// iOS tells networks apart by BSSID: where none is known, one made from the name.
void bssidOf(const std::string& ssid, uint8_t* out) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : ssid) h = (h ^ c) * 1099511628211ull;
    for (int i = 0; i < 6; i++) out[i] = h >> (8 * i);
    out[0] = (out[0] & 0xfc) | 0x02;  // locally administered, unicast
}

// Asks igsi-wifi to join what iOS asked for.
bool join(const JoinRequest& j, const std::vector<Network>& networks) {
    if (j.ssidLength < 1 || j.ssidLength > sizeof(j.ssid) || j.keyLength > sizeof(j.key))
        return false;
    const std::string ssid(reinterpret_cast<const char*>(j.ssid), j.ssidLength);
    std::string key(reinterpret_cast<const char*>(j.key), j.keyLength);
    // A derived key is WPA2's; a passphrase does for SAE too, where the network has only that.
    std::string security = "psk";
    if (j.kind == kJoinOpen) {
        security = "open";
        key.clear();
    } else if (j.kind == kJoinPmk) {
        key = igsi::toHex(key);  // as 64 hex digits
    }
    for (const auto& n : networks) {
        if (n.ssid != ssid) continue;
        if (j.kind == kJoinPassphrase && n.security == kSecWpa3Sae) security = "sae";
    }
    return ask("JOIN\t" + igsi::toHex(ssid) + "\t" + security + "\t" +
               (key.empty() ? "-" : igsi::toHex(key))) == "OK\n";
}

Report report(const std::vector<Network>& networks) {
    Report r{};
    r.magic = kReportMagic;
    auto f = Split(android::base::Trim(ask("STATUS")), "\t");
    if (f.size() < 4 || f[0] != "STATE") return r;
    r.powered = f[1] != "off";
    const std::string joined = android::base::Trim(ask("JOINED"));
    if (joined == "JOINED\twrong-password") r.joinFailed = kJoinWrongPassword;
    if (joined == "JOINED\tfailed") r.joinFailed = kJoinFailed;
    if (f[1] != "online" || f[2] == "-") return r;
    const std::string ssid = igsi::fromHex(f[2]);
    r.associated = 1;
    r.ssidLength = std::min(ssid.size(), sizeof(r.ssid));
    memcpy(r.ssid, ssid.data(), r.ssidLength);
    bssidOf(ssid, r.bssid);
    r.rssi = -55;
    r.frequency = kFrequency;  // link speed 0 is "unknown"
    for (const auto& n : networks) {
        if (n.ssid == ssid) {
            r.rssi = n.dbm;
            r.security = n.security;
        }
    }
    // The access point in use, as the supplicant has it: LINK <bssid> <MHz> <dBm> <Mbit/s>.
    auto l = Split(android::base::Trim(ask("LINK")), "\t");
    if (l.size() >= 5 && l[0] == "LINK" && parseBssid(l[1], r.bssid)) {
        if (l[2] != "-") r.frequency = atoi(l[2].c_str());
        if (l[3] != "-") r.rssi = atoi(l[3].c_str());
        if (l[4] != "-") r.linkSpeed = atoi(l[4].c_str());
        // The list may not have the network in use: no security would show it as open.
        if (l.size() >= 6) r.security = securityOf(l[5]);
    }
    // What igsi-wifi published for ikernel: address, mask, gateway, flags (2: Wi-Fi's, not
    // igsi-cellular's).
    std::string v4;
    if (android::base::ReadFileToString("/data/igsi/network-v4", &v4) && v4.size() >= 16 &&
        (v4[15] & 2)) {
        memcpy(&r.address, v4.data(), 4);
        memcpy(&r.mask, v4.data() + 4, 4);
        memcpy(&r.gateway, v4.data() + 8, 4);
    }
    return r;
}

std::string scanRecord(const std::vector<Network>& networks, uint32_t seq) {
    const uint32_t count = std::min(networks.size(), kMaxScanResults);
    const uint32_t header[] = {kScanMagic, seq, count};
    std::string out(reinterpret_cast<const char*>(header), sizeof(header));
    // Each name's strongest access point: AP <bssid> <MHz> <dBm> <ssid>.
    std::map<std::string, std::vector<std::string>> best;
    for (const auto& line : Split(ask("APS"), "\n")) {
        auto f = Split(line, "\t");
        if (f.size() < 5 || f[0] != "AP") continue;
        auto& b = best[igsi::fromHex(f[4])];
        if (b.empty() || atoi(f[3].c_str()) > atoi(b[3].c_str())) b = f;
    }
    for (uint32_t i = 0; i < count; i++) {
        const Network& n = networks[i];
        ScanEntry e{};
        e.rssi = n.dbm;
        e.frequency = kFrequency;
        e.security = n.security;
        e.ssidLength = n.ssid.size();
        memcpy(e.ssid, n.ssid.data(), n.ssid.size());
        bssidOf(n.ssid, e.bssid);
        if (auto it = best.find(n.ssid); it != best.end()) {
            parseBssid(it->second[1], e.bssid);
            if (atoi(it->second[2].c_str()) > 0) e.frequency = atoi(it->second[2].c_str());
        }
        out.append(reinterpret_cast<const char*>(&e), sizeof(e));
    }
    return out;
}

bool sendAll(int fd, const void* data, size_t size) {
    return android::base::WriteFully(fd, data, size);
}

// Serves one ikernel until it goes.
void session(int fd) {
    std::vector<Network> networks;
    Report last{};
    std::string lastScan;
    uint32_t scanSeq = 0;
    Command command{};
    size_t have = 0;
    int64_t nextList = 0, nextStatus = 0, scanned = 0;
    bool first = true;
    for (;;) {
        const int64_t now = nowMs();
        if (now >= nextList) {
            std::vector<Network> fresh;
            if (listNetworks(&fresh)) networks = std::move(fresh);
            // Results come in over a few seconds after a scan.
            nextList = now + (now - scanned < 8000 ? 1500 : 10000);
            std::string record = scanRecord(networks, 0);
            if (record != lastScan) {
                lastScan = record;
                record = scanRecord(networks, ++scanSeq);
                ALOGD("%zu networks nearby", networks.size());
                if (!sendAll(fd, record.data(), record.size())) return;
            }
            nextStatus = 0;
        }
        if (now >= nextStatus) {
            const Report r = report(networks);
            if (first || memcmp(&r, &last, sizeof(r)) != 0) {
                if (r.associated != last.associated || r.powered != last.powered || first) {
                    ALOGI("Wi-Fi %s, %s", r.powered ? "on" : "off",
                          r.associated ? "connected" : "not connected");
                }
                if (!sendAll(fd, &r, sizeof(r))) return;
                last = r;
                first = false;
            }
            nextStatus = now + 1000;
        }
        pollfd p{fd, POLLIN, 0};
        const int64_t wait = std::max<int64_t>(0, std::min(nextList, nextStatus) - nowMs());
        if (poll(&p, 1, wait) <= 0) continue;
        const ssize_t n = read(fd, reinterpret_cast<char*>(&command) + have, sizeof(command) - have);
        if (n <= 0) return;
        have += n;
        if (have < sizeof(command)) continue;
        have = 0;
        if (command.magic != kCommandMagic) return;
        if (command.op == kCmdJoin) {
            JoinRequest j{};
            if (command.arg != sizeof(j) || !android::base::ReadFully(fd, &j, sizeof(j))) return;
            // The answer to an earlier one must not count for this.
            Report r = report(networks);
            r.joinFailed = 0;
            if (!sendAll(fd, &r, sizeof(r))) return;
            const bool asked = join(j, networks);
            memset(&j, 0, sizeof(j));  // the password's copy
            asm volatile("" : : "r"(&j) : "memory");
            ALOGI("iOS asked to join a network: %s", asked ? "joining" : "refused");
            r = report(networks);
            if (!asked) r.joinFailed = kJoinFailed;
            if (!sendAll(fd, &r, sizeof(r))) return;
            last = r;
            nextStatus = nowMs() + 1000;
        }
        if (command.op == kCmdScan) {
            ask("SCAN");
            scanned = nowMs();
            nextList = scanned + 1500;
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    sockaddr_un a{AF_UNIX, {}};
    if (argc != 2 || strlen(argv[1]) >= sizeof(a.sun_path)) {
        ALOGE("usage: igsi-wifilink <ikernel's Wi-Fi socket>");
        return 2;
    }
    strlcpy(a.sun_path, argv[1], sizeof(a.sun_path));
    for (;;) {
        if (seteuid(kIdroidUid) != 0) return 1;
        unique_fd fd = connectTo(a, sizeof(a));
        if (seteuid(0) != 0) return 1;
        ucred peer{};
        socklen_t length = sizeof(peer);
        if (fd.ok() && getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) == 0 &&
            peer.uid == kIdroidUid) {
            session(fd);
        }
        // ikernel waits only two seconds for the first report.
        usleep(200000);
    }
}
