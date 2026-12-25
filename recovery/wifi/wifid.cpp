// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-wifi: Wi-Fi with no Android framework. It does what WifiService, IpClient and
// ConnectivityService would: powers the radio through the vendor's Wi-Fi HAL, drives the
// vendor's wpa_supplicant by its control socket, gets an address with libnetutils' DHCP
// client, and makes the network netd's default one so that every program can use it.
// Saved networks are wpa_supplicant's own configuration file.

#define LOG_TAG "igsi-wifi"

#include <dirent.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <aidl/android/hardware/wifi/IWifi.h>
#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/net/IDnsResolver.h>
#include <android/net/INetd.h>
#include <binder/IServiceManager.h>
#include <cutils/sockets.h>
#include <log/log.h>
#include <netutils/ifc.h>

#include "hidl.h"
#include "mode.h"
#include "protocol.h"

extern "C" {
int do_dhcp(char* ifname);
void get_dhcp_info(uint32_t* ipaddr, uint32_t* gateway, uint32_t* prefixLength, uint32_t* dns1,
                   uint32_t* dns2, uint32_t* server, uint32_t* lease);
}

using android::base::GetProperty;
using android::base::SetProperty;
using android::base::Split;
using android::base::StartsWith;
using namespace std::string_literals;

namespace {

constexpr char kDir[] = "/data/vendor/wifi/wpa";
constexpr char kCtrlDir[] = "/data/vendor/wifi/wpa/sockets";
constexpr char kConf[] = "/data/vendor/wifi/wpa/igsi.conf";
constexpr char kOverlay[] = "/vendor/etc/wifi/wpa_supplicant_overlay.conf";
constexpr int kNetId = 100;
constexpr uid_t kWifiUid = 1010;

std::mutex gLock;
std::string gIface = "wlan0";
std::string gState = "off", gSsid, gAddress;
std::atomic<int> gAttempt{0};  // a new CONNECT or a lost link ends the DHCP of the last
std::atomic<bool> gLinked{false};  // the supplicant says so again and again
std::atomic<bool> gJoinedByRequest{false};
std::string gJoin = "none";  // how the last JOIN went
std::atomic<int> gJoinSerial{0};
std::mutex gJoinLock;  // JOIN's changes to the saved networks
std::atomic<bool> gReady{false};  // gIface is settled and the supplicant has it

void setState(const std::string& state) {
    std::lock_guard<std::mutex> l(gLock);
    if (gState != state) ALOGI("state: %s", state.c_str());
    gState = state;
}

// ---- wpa_supplicant's control sockets ----

// A datagram socket of ours that the supplicant (running as user wifi) can answer to.
class Ctrl {
public:
    ~Ctrl() { close(); }

    bool open(const std::string& path) {
        close();
        static std::atomic<int> next{0};
        mFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        mLocal = kCtrlDir + "/igsi_"s + std::to_string(getpid()) + "_" + std::to_string(next++);
        sockaddr_un local{AF_UNIX, {}}, remote{AF_UNIX, {}};
        strlcpy(local.sun_path, mLocal.c_str(), sizeof(local.sun_path));
        strlcpy(remote.sun_path, path.c_str(), sizeof(remote.sun_path));
        unlink(mLocal.c_str());
        if (bind(mFd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 ||
            chown(mLocal.c_str(), kWifiUid, kWifiUid) != 0 || chmod(mLocal.c_str(), 0770) != 0 ||
            connect(mFd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != 0) {
            ALOGW("%s: %s", path.c_str(), strerror(errno));
            close();
            return false;
        }
        return true;
    }

    void close() {
        if (mFd >= 0) ::close(mFd);
        if (!mLocal.empty()) unlink(mLocal.c_str());
        mFd = -1;
        mLocal.clear();
    }

    bool read(std::string* out, int timeoutMs) {
        pollfd p{mFd, POLLIN, 0};
        if (mFd < 0 || poll(&p, 1, timeoutMs) <= 0) return false;
        static thread_local char buf[65536];
        ssize_t n = recv(mFd, buf, sizeof(buf), 0);
        if (n < 0) return false;
        out->assign(buf, n);
        return true;
    }

    std::string ask(const std::string& command) {
        if (mFd < 0 || send(mFd, command.data(), command.size(), 0) < 0) return "";
        std::string reply;
        while (read(&reply, 5000)) {
            if (!StartsWith(reply, "<")) return reply;  // "<3>..." are events
        }
        return "";
    }

private:
    int mFd = -1;
    std::string mLocal;
};

std::string command(const std::string& c) {
    Ctrl ctrl;
    if (!ctrl.open(kCtrlDir + "/"s + gIface)) return "";
    return ctrl.ask(c);
}

bool ok(const std::string& c) {
    return StartsWith(command(c), "OK");
}

// wpa_supplicant's printf_encode: how it prints SSIDs.
std::string decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out += s[i];
            continue;
        }
        char c = s[++i];
        if (c == 'x' && i + 2 < s.size()) {
            out += igsi::fromHex(s.substr(i + 1, 2));
            i += 2;
        } else {
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'e' ? '\x1b' : c;
        }
    }
    return out;
}

// ---- the radio and the supplicant ----

std::shared_ptr<aidl::android::hardware::wifi::IWifi> gWifi;  // held: the HAL is lazy

// Loads the driver and makes the station interface, whatever that takes on this device.
void startHal() {
    using namespace aidl::android::hardware::wifi;
    const std::string name = std::string(IWifi::descriptor) + "/default";
    if (!AServiceManager_isDeclared(name.c_str())) {
        if (!igsi::startHidlWifi(&gIface)) {
            ALOGW("no Wi-Fi HAL; hoping the interface is there already");
        }
        return;
    }
    gWifi = IWifi::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
    if (!gWifi) return;
    auto s = gWifi->start();
    if (!s.isOk()) ALOGW("IWifi.start: %s", s.getDescription().c_str());
    std::vector<int32_t> chips;
    if (!gWifi->getChipIds(&chips).isOk() || chips.empty()) return;
    std::shared_ptr<IWifiChip> chip;
    if (!gWifi->getChip(chips[0], &chip).isOk() || !chip) return;
    std::vector<std::string> names;
    if (chip->getStaIfaceNames(&names).isOk() && !names.empty()) {
        gIface = names[0];
        return;
    }
    std::vector<IWifiChip::ChipMode> modes;
    chip->getAvailableModes(&modes);
    if (const auto* mode = igsi::stationMode(modes, IfaceConcurrencyType::STA)) {
        s = chip->configureChip(mode->id);
        if (!s.isOk()) ALOGW("configureChip: %s", s.getDescription().c_str());
    }
    std::shared_ptr<IWifiStaIface> iface;
    s = chip->createStaIface(&iface);
    std::string n;
    if (s.isOk() && iface && iface->getName(&n).isOk()) gIface = n;
    else ALOGW("createStaIface: %s", s.getDescription().c_str());
}

void writeConf() {
    if (access(kConf, F_OK) == 0) return;
    std::string conf = "update_config=1\npmf=1\nsae_pwe=2\n", overlay;
    if (android::base::ReadFileToString(kOverlay, &overlay)) conf += overlay;
    android::base::WriteStringToFile(conf, kConf, 0660, kWifiUid, kWifiUid);
}

// Sockets left behind by an earlier run of us.
void removeOldSockets() {
    DIR* dir = opendir(kCtrlDir);
    if (!dir) return;
    while (dirent* e = readdir(dir)) {
        if (StartsWith(e->d_name, "igsi_")) unlinkat(dirfd(dir), e->d_name, 0);
    }
    closedir(dir);
}

// The vendor's wpa_supplicant service, and our interface added to it.
bool startSupplicant() {
    mkdir(kDir, 0770);
    mkdir(kCtrlDir, 0770);
    chown(kDir, kWifiUid, kWifiUid);
    chown(kCtrlDir, kWifiUid, kWifiUid);
    removeOldSockets();  // before the first of our own
    writeConf();
    SetProperty("ctl.start", "wpa_supplicant");
    Ctrl global;
    for (int i = 0; i < 50; i++) {
        usleep(200000);
        if (GetProperty("init.svc.wpa_supplicant", "") != "running") continue;
        if (global.open(ANDROID_SOCKET_DIR "/wpa_"s + gIface) && global.ask("PING") == "PONG\n") {
            break;
        }
    }
    std::string r = global.ask("INTERFACE_ADD " + gIface + "\t" + kConf + "\tnl80211\t" + kCtrlDir);
    ALOGI("INTERFACE_ADD %s: %s", gIface.c_str(), android::base::Trim(r).c_str());
    for (int i = 0; i < 20; i++) {
        if (command("PING") == "PONG\n") return true;
        usleep(200000);
    }
    return false;
}

// ---- what iOS is told of the network ----

// ikernel reads two files beside the root, which the app's NetworkLink writes where there is
// a framework: network-v4, one 16-byte record per address (address, mask, gateway, flags; all
// network order), and network-dns, one server a line. It trusts them while their writer holds
// a write lock on network-dns.lock. An empty pair says there is no network.
constexpr char kGuestDir[] = "/data/igsi";
constexpr uint32_t kDefaultRoute = 1, kWifi = 2, kTransportKnown = 4, kCostKnown = 32;
constexpr uid_t kIdroidUid = 2900;

void publishFile(const std::string& name, const std::string& content) {
    const std::string path = kGuestDir + "/"s + name, tmp = path + ".tmp";
    unlink(tmp.c_str());
    if (!android::base::WriteStringToFile(content, tmp, 0644, kIdroidUid, kIdroidUid) ||
        rename(tmp.c_str(), path.c_str()) != 0) {
        ALOGW("%s: %s", path.c_str(), strerror(errno));
        unlink(path.c_str());
    }
}

void publish(const std::string& v4, const std::string& dns) {
    publishFile("network-dns", dns);
    publishFile("network-v4", v4);
}

void lockPublication() {
    const std::string path = kGuestDir + "/network-dns.lock"s;
    static int fd = -1;  // held for as long as this process lives
    // Not through a link: the directory is iDroid's user's, and the file is given to it.
    fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    struct flock lock {};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (fd < 0 || fchown(fd, kIdroidUid, kIdroidUid) != 0) {
        ALOGW("%s: %s", path.c_str(), strerror(errno));
    } else if (fcntl(fd, F_SETLK, &lock) != 0) {
        // igsi-cellular has it, from while we did not run: ours once it lets go.
        std::thread([lock]() mutable {
            while (fcntl(fd, F_SETLKW, &lock) != 0 && errno == EINTR) {}
        }).detach();
    }
}

// ---- the network ----

android::sp<android::net::INetd> netd() {
    return android::waitForService<android::net::INetd>(android::String16("netd"));
}

std::string ip(uint32_t a) {
    char s[INET_ADDRSTRLEN] = "";
    inet_ntop(AF_INET, &a, s, sizeof(s));
    return s;
}

// netd's rule for the default network only takes sockets marked with no network at all, and the
// rule by which it takes the others is Java's to ask for. Without this one a connect() from a
// marked socket, or from one that never met libnetd_client (Go), has no route. Sockets bound to a
// network explicitly keep netd's rules.
void defaultRule(const std::string& table) {
    static std::string current;  // the table of the rule in place
    auto run = [](const char* op, const std::string& t) {
        const pid_t pid = fork();
        if (pid == 0) {
            execl("/system/bin/ip", "ip", "rule", op, "from", "all", "fwmark", "0x0/0x10000", "iif",
                  "lo", "lookup", t.c_str(), "priority", "31500", nullptr);
            _exit(127);
        }
        int status = 0;
        if (pid < 0 || waitpid(pid, &status, 0) != pid || status != 0) {
            ALOGW("ip rule %s %s: failed", op, t.c_str());
        }
    };
    if (!current.empty()) run("del", current);
    current = table;
    if (!current.empty()) run("add", current);
}

void netDown() {
    defaultRule("");
    publish("", "");
    auto n = netd();
    if (n) n->networkDestroy(kNetId);
    ifc_clear_addresses(gIface.c_str());
}

bool netUp(uint32_t address, uint32_t gateway, uint32_t prefix, uint32_t dns1, uint32_t dns2) {
    auto n = netd();
    if (!n) return false;
    n->networkDestroy(kNetId);  // what an earlier run left
    android::net::NativeNetworkConfig config;
    config.netId = kNetId;
    config.networkType = android::net::NativeNetworkType::PHYSICAL;
    config.permission = android::net::INetd::PERMISSION_NONE;
    auto s = n->networkCreate(config);
    if (s.isOk()) s = n->networkAddInterface(kNetId, gIface);
    const uint32_t mask = prefix ? htonl(~0u << (32 - prefix)) : 0;
    auto route = [&](const std::string& destination, const std::string& nextHop) {
        android::net::RouteInfoParcel r;
        r.destination = destination;
        r.ifName = gIface;
        r.nextHop = nextHop;
        return n->networkAddRouteParcel(kNetId, r);
    };
    // The subnet first: the gateway is reached by it.
    if (s.isOk()) s = route(ip(address & mask) + "/" + std::to_string(prefix), "");
    if (s.isOk()) s = route("0.0.0.0/0", ip(gateway));
    if (s.isOk()) s = n->networkSetDefault(kNetId);
    if (!s.isOk()) {
        ALOGE("netd: %s", s.toString8().c_str());
        return false;
    }
    // netd numbers an interface's table from its index.
    defaultRule(std::to_string(1000 + if_nametoindex(gIface.c_str())));
    auto resolver = android::waitForService<android::net::IDnsResolver>(
            android::String16("dnsresolver"));
    if (!resolver) return false;
    resolver->createNetworkCache(kNetId);
    android::net::ResolverParamsParcel p;
    p.netId = kNetId;
    p.sampleValiditySeconds = 1800;
    p.successThreshold = 25;
    p.minSamples = 8;
    p.maxSamples = 64;
    p.baseTimeoutMsec = 5000;
    p.retryCount = 2;
    if (dns1) p.servers.push_back(ip(dns1));
    if (dns2) p.servers.push_back(ip(dns2));
    if (p.servers.empty()) p.servers.push_back(ip(gateway));
    p.transportTypes = {1 /* TRANSPORT_WIFI */};
    s = resolver->setResolverConfiguration(p);
    if (!s.isOk()) {
        ALOGE("resolver: %s", s.toString8().c_str());
        return false;
    }
    const uint32_t flags = htonl(kDefaultRoute | kWifi | kTransportKnown | kCostKnown |
                                 if_nametoindex(gIface.c_str()) << 8);
    std::string v4, dns;
    for (uint32_t word : {address, mask, gateway, flags}) {
        v4.append(reinterpret_cast<const char*>(&word), sizeof(word));
    }
    for (const auto& server : p.servers) dns += server + "\n";
    publish(v4, dns);
    return true;
}

// The clock decides whether a server's certificate is good, and nothing else sets it here.
// Whether the time server answered.
bool syncClock() {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo("time.android.com", "123", &hints, &res) != 0 || !res) return false;
    bool answered = false;
    int fd = socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, 0);
    uint8_t packet[48] = {0x23};  // NTP version 4, client
    timeval timeout{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (sendto(fd, packet, sizeof(packet), 0, res->ai_addr, res->ai_addrlen) == sizeof(packet) &&
        recv(fd, packet, sizeof(packet), 0) == sizeof(packet)) {
        uint32_t seconds;
        memcpy(&seconds, packet + 40, 4);
        const time_t now = static_cast<time_t>(ntohl(seconds)) - 2208988800;
        answered = now > 1700000000;
        if (answered && llabs(now - time(nullptr)) > 30) {
            timeval tv{now, 0};
            if (settimeofday(&tv, nullptr) == 0) ALOGI("clock set from the network");
        }
    }
    close(fd);
    freeaddrinfo(res);
    return answered;
}

// Before the next try for an address, unless another attempt takes over.
void retryLater(int attempt) {
    setState("failed");
    for (int i = 0; i < 15 && attempt == gAttempt; i++) sleep(1);
}

// Seconds since boot, those the phone slept through too (sleep/).
int64_t uptime() {
    timespec t{};
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec;
}

// Gets an address and keeps its lease, until another attempt takes over.
void configure(int attempt) {
    static std::mutex one;
    std::lock_guard<std::mutex> l(one);
    while (attempt == gAttempt) {
        setState("obtaining");
        // Not to be suspended halfway. A wake lock that ends by itself.
        android::base::WriteStringToFile("igsi-wifi 30000000000", "/sys/power/wake_lock");
        ifc_init();
        std::string iface = gIface;
        const int r = do_dhcp(iface.data());
        // It also fails when only its own default route, in the main table, is refused: that
        // route is of no use here, netd's is. The address says whether there is a lease.
        in_addr_t got = 0;
        ifc_init();
        ifc_get_addr(gIface.c_str(), &got);
        ifc_close();
        if (attempt != gAttempt) return;
        if (r != 0 && got == 0) {
            // Nobody is there to ask again. do_dhcp has taken any old address away.
            netDown();
            retryLater(attempt);
            continue;
        }
        uint32_t address, gateway, prefix, dns1, dns2, server, lease;
        get_dhcp_info(&address, &gateway, &prefix, &dns1, &dns2, &server, &lease);
        if (!netUp(address, gateway, prefix, dns1, dns2)) {
            retryLater(attempt);
            continue;
        }
        {
            std::lock_guard<std::mutex> g(gLock);
            gAddress = ip(address);
        }
        bool synced = syncClock();
        setState("online");
        // Ask again well before the lease ends.
        const int64_t until = uptime() + std::clamp(lease / 4 * 3, 60u, 86400u);
        for (uint32_t i = 1; uptime() < until && attempt == gAttempt; i++) {
            sleep(1);
            if (!synced && i % 20 == 0) synced = syncClock();
        }
    }
}

std::string field(const std::string& status, const std::string& key) {
    for (const auto& line : Split(status, "\n")) {
        if (StartsWith(line, key + "=")) return line.substr(key.size() + 1);
    }
    return "";
}

void connected() {
    if (gLinked.exchange(true)) return;
    // SELECT_NETWORK disabled the others; any saved one is to be joined again. Once: the
    // supplicant answers this with another CONNECTED event.
    if (gJoinedByRequest.exchange(false)) {
        ok("ENABLE_NETWORK all");
        ok("SAVE_CONFIG");
    }
    const std::string status = command("STATUS");
    {
        std::lock_guard<std::mutex> l(gLock);
        gSsid = decode(field(status, "ssid"));
    }
    std::thread(configure, ++gAttempt).detach();
}

void disconnected() {
    gLinked = false;
    ++gAttempt;
    netDown();
    std::lock_guard<std::mutex> l(gLock);
    gAddress.clear();
}

void monitor() {
    Ctrl events;
    if (!events.open(kCtrlDir + "/"s + gIface) || !StartsWith(events.ask("ATTACH"), "OK")) {
        ALOGE("cannot follow the supplicant");
        exit(1);
    }
    setState("idle");
    if (field(command("STATUS"), "wpa_state") == "COMPLETED") connected();
    command("SCAN");
    for (;;) {
        std::string e;
        if (!events.read(&e, 5000)) {
            if (command("PING") != "PONG\n") {
                ALOGE("the supplicant has gone");
                exit(1);  // init starts us, and it, again
            }
            continue;
        }
        if (e.find("CTRL-EVENT-CONNECTED") != std::string::npos) {
            connected();
        } else if (e.find("CTRL-EVENT-DISCONNECTED") != std::string::npos) {
            disconnected();
            std::lock_guard<std::mutex> l(gLock);
            if (gState != "wrong-password") gState = "connecting";
        } else if (e.find("CTRL-EVENT-SSID-TEMP-DISABLED") != std::string::npos) {
            setState(e.find("WRONG_KEY") != std::string::npos ? "wrong-password" : "failed");
        } else if (e.find("CTRL-EVENT-ASSOC-REJECT") != std::string::npos) {
            ALOGW("association rejected");
        }
    }
}

// ---- requests ----

// wpa_supplicant's saved networks: id by SSID.
std::map<std::string, std::string> saved() {
    std::map<std::string, std::string> out;
    for (const auto& line : Split(command("LIST_NETWORKS"), "\n")) {
        auto f = Split(line, "\t");
        if (f.size() >= 2 && !f[0].empty() && isdigit(f[0][0])) out[decode(f[1])] = f[0];
    }
    return out;
}

std::string security(const std::string& flags) {
    if (flags.find("EAP") != std::string::npos) return "eap";
    if (flags.find("PSK") != std::string::npos) return "psk";  // WPA2, or WPA2/WPA3 mixed
    if (flags.find("SAE") != std::string::npos) return "sae";
    if (flags.find("OWE") != std::string::npos) return "owe";
    return "open";
}

std::string list() {
    const auto known = saved();
    std::map<std::string, std::pair<int, std::string>> best;  // by SSID
    for (const auto& line : Split(command("SCAN_RESULTS"), "\n")) {
        auto f = Split(line, "\t");
        if (f.size() < 5 || f[0].find(':') == std::string::npos) continue;
        const std::string ssid = decode(f[4]);
        if (ssid.empty() || ssid.find_first_not_of('\0') == std::string::npos) continue;
        const int dbm = atoi(f[2].c_str());
        auto it = best.find(ssid);
        if (it == best.end() || dbm > it->second.first) best[ssid] = {dbm, security(f[3])};
    }
    std::string out;
    for (const auto& [ssid, n] : best) {
        out += "NET\t" + std::to_string(n.first) + "\t" + n.second + "\t" +
               (known.count(ssid) ? "1" : "0") + "\t" + igsi::toHex(ssid) + "\n";
    }
    return out + "END\n";
}

std::string link() {
    const std::string status = command("STATUS");
    const std::string bssid = field(status, "bssid");
    if (field(status, "wpa_state") != "COMPLETED" || bssid.empty()) return "LINK\t-\n";
    const std::string signal = command("SIGNAL_POLL");
    auto value = [&](const char* key) {
        const std::string v = android::base::Trim(field(signal, key));
        return v.empty() ? std::string("-") : v;
    };
    std::string freq = value("FREQUENCY");
    if (freq == "-") freq = field(status, "freq");
    return "LINK\t" + bssid + "\t" + (freq.empty() ? "-" : freq) + "\t" + value("RSSI") + "\t" +
           value("LINKSPEED") + "\t" + security(field(status, "key_mgmt")) + "\n";
}

std::string accessPoints() {
    std::string out;
    for (const auto& line : Split(command("SCAN_RESULTS"), "\n")) {
        auto f = Split(line, "\t");
        if (f.size() < 5 || f[0].find(':') == std::string::npos) continue;
        out += "AP\t" + f[0] + "\t" + f[1] + "\t" + f[2] + "\t" + igsi::toHex(decode(f[4])) + "\n";
    }
    return out + "END\n";
}

// A new saved network's id, or "".
std::string addNetwork(const std::string& ssid, const std::string& sec, const std::string& pass) {
    std::string id = android::base::Trim(command("ADD_NETWORK"));
    if (id.empty() || !isdigit(id[0])) return "";
    auto set = [&](const std::string& k, const std::string& v) {
        return ok("SET_NETWORK " + id + " " + k + " " + v);
    };
    bool good = set("ssid", igsi::toHex(ssid)) && set("scan_ssid", "1");
    if (sec == "open") {
        good = good && set("key_mgmt", "NONE");
    } else if (sec == "owe") {
        good = good && set("key_mgmt", "OWE") && set("ieee80211w", "2");
    } else if (sec == "sae") {
        good = good && set("key_mgmt", "SAE") && set("ieee80211w", "2") &&
               set("sae_password", "\"" + pass + "\"");
    } else {
        // 64 hex digits are the key itself.
        const bool raw = pass.size() == 64 &&
                         pass.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
        good = good && set("key_mgmt", "WPA-PSK") && set("ieee80211w", "1") &&
               set("psk", raw ? pass : "\"" + pass + "\"");
    }
    if (good) return id;
    ok("REMOVE_NETWORK " + id);
    return "";
}

// Waits for JOIN's network to be joined. Until then nothing is saved, and the others, which
// SELECT_NETWORK disabled, stay so.
void finishJoin(int serial, const std::string& ssid, const std::string& id) {
    std::string result = "failed";
    for (int i = 0; i < 40 && serial == gJoinSerial; i++) {
        usleep(500000);
        const std::string status = command("STATUS");
        if (field(status, "wpa_state") == "COMPLETED" && field(status, "id") == id) {
            result = "ok";
            break;
        }
        bool wrong = false;
        for (const auto& line : Split(command("LIST_NETWORKS"), "\n")) {
            auto f = Split(line, "\t");
            wrong |= f.size() >= 4 && f[0] == id && f[3].find("TEMP-DISABLED") != std::string::npos;
        }
        if (wrong) {
            result = "wrong-password";
            break;
        }
    }
    std::lock_guard<std::mutex> one(gJoinLock);
    if (serial != gJoinSerial) {
        ok("REMOVE_NETWORK " + id);  // another request has taken over
        return;
    }
    if (result == "ok") {
        for (const auto& line : Split(command("LIST_NETWORKS"), "\n")) {
            auto f = Split(line, "\t");
            if (f.size() >= 2 && !f[0].empty() && isdigit(f[0][0]) && f[0] != id &&
                decode(f[1]) == ssid) {
                ok("REMOVE_NETWORK " + f[0]);
            }
        }
    } else {
        ok("REMOVE_NETWORK " + id);
    }
    ok("ENABLE_NETWORK all");
    ok("SAVE_CONFIG");
    if (result != "ok") ok("REASSOCIATE");
    ALOGI("join: %s", result.c_str());
    std::lock_guard<std::mutex> l(gLock);
    gJoin = result;
}

bool join(const std::string& ssid, const std::string& sec, const std::string& pass) {
    std::lock_guard<std::mutex> one(gJoinLock);
    const int serial = ++gJoinSerial;
    const std::string id = addNetwork(ssid, sec, pass);
    if (!id.empty()) {
        ++gAttempt;
        gLinked = false;
        gJoinedByRequest = false;  // finishJoin enables the others and saves
    }
    const bool good = !id.empty() && ok("SELECT_NETWORK " + id);
    {
        std::lock_guard<std::mutex> l(gLock);
        gJoin = good ? "pending" : "failed";
        if (good) {
            gSsid = ssid;
            gState = "connecting";
        }
    }
    if (good) {
        std::thread(finishJoin, serial, ssid, id).detach();
    } else if (!id.empty()) {
        ok("REMOVE_NETWORK " + id);
        ok("ENABLE_NETWORK all");
    }
    return good;
}

bool connectTo(const std::string& ssid, const std::string& sec, const std::string& pass) {
    ++gJoinSerial;  // ends a JOIN in progress
    const auto known = saved();
    std::string id;
    auto it = known.find(ssid);
    if (it != known.end() && pass.empty()) {
        id = it->second;
    } else {
        if (it != known.end()) ok("REMOVE_NETWORK " + it->second);
        id = addNetwork(ssid, sec, pass);
        if (id.empty()) return false;
    }
    ++gAttempt;
    gLinked = false;
    gJoinedByRequest = true;
    {
        std::lock_guard<std::mutex> l(gLock);
        gSsid = ssid;
        gState = "connecting";
    }
    const bool good = ok("SELECT_NETWORK " + id);
    ok("SAVE_CONFIG");
    return good;
}

std::string handle(const std::string& request) {
    auto f = Split(request, "\t");
    // Until then gIface is being written by the thread that brings the radio up.
    if (!gReady && f[0] != "STATUS") return "FAIL\n";
    if (f[0] == "SCAN") {
        command("SCAN");
        return "OK\n";
    }
    if (f[0] == "LIST") return list();
    if (f[0] == "LINK") return link();
    if (f[0] == "APS") return accessPoints();
    if (f[0] == "STATUS") {
        std::lock_guard<std::mutex> l(gLock);
        return "STATE\t" + gState + "\t" + (gSsid.empty() ? "-" : igsi::toHex(gSsid)) + "\t" +
               (gAddress.empty() ? "-" : gAddress) + "\n";
    }
    if (f[0] == "CONNECT" && f.size() == 4) {
        const std::string pass = f[3] == "-" ? "" : igsi::fromHex(f[3]);
        return connectTo(igsi::fromHex(f[1]), f[2], pass) ? "OK\n" : "FAIL\n";
    }
    if (f[0] == "JOIN" && f.size() == 4) {
        const std::string pass = f[3] == "-" ? "" : igsi::fromHex(f[3]);
        return join(igsi::fromHex(f[1]), f[2], pass) ? "OK\n" : "FAIL\n";
    }
    if (f[0] == "JOINED") {
        std::lock_guard<std::mutex> l(gLock);
        return "JOINED\t" + gJoin + "\n";
    }
    if (f[0] == "FORGET" && f.size() == 2) {
        const auto known = saved();
        auto it = known.find(igsi::fromHex(f[1]));
        if (it == known.end()) return "FAIL\n";
        ok("REMOVE_NETWORK " + it->second);
        ok("SAVE_CONFIG");
        return "OK\n";
    }
    return "FAIL\n";
}

int listenSocket() {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{AF_UNIX, {}};
    memcpy(a.sun_path + 1, igsi::kSocket, strlen(igsi::kSocket));
    const socklen_t len = offsetof(sockaddr_un, sun_path) + 1 + strlen(igsi::kSocket);
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), len) != 0 || listen(fd, 8) != 0) {
        ALOGE("socket: %s", strerror(errno));
        exit(1);
    }
    return fd;
}

}  // namespace

int main() {
    signal(SIGPIPE, SIG_IGN);
    lockPublication();
    publish("", "");
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    const int server = listenSocket();

    std::thread([] {
        startHal();
        ifc_init();
        ifc_up(gIface.c_str());
        ifc_close();
        // IPv4 only: no network is made for IPv6, so an address would only mislead.
        android::base::WriteStringToFile("1", "/proc/sys/net/ipv6/conf/" + gIface + "/disable_ipv6");
        if (!startSupplicant()) {
            ALOGE("wpa_supplicant did not take %s", gIface.c_str());
            exit(1);
        }
        gReady = true;
        monitor();
    }).detach();

    for (;;) {
        const int c = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) continue;
        ucred peer{};
        socklen_t len = sizeof(peer);
        timeval timeout{2, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == 0) {
            std::string request;
            char ch;
            while (request.size() < 1024 && read(c, &ch, 1) == 1 && ch != '\n') request += ch;
            const std::string reply = handle(request);
            android::base::WriteFully(c, reply.data(), reply.size());
        }
        close(c);
    }
}
