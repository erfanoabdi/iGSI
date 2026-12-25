// SPDX-License-Identifier: GPL-3.0-or-later

#define LOG_TAG "igsi-cellular"

#include <android-base/file.h>
#include <android/net/IDnsResolver.h>
#include <android/net/INetd.h>
#include <arpa/inet.h>
#include <binder/IServiceManager.h>
#include <fcntl.h>
#include <log/log.h>
#include <net/if.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include "net.h"

namespace igsi::cellular {
namespace {

using android::net::INetd;

constexpr int kNetId = 101, kWifiNetId = 100;  // wifid.cpp's
// ikernel's two files (recovery/wifi/wifid.cpp says what they are): one 16-byte record per
// address, and one DNS server a line.
constexpr char kV4[] = "/data/igsi/network-v4";
constexpr char kDns[] = "/data/igsi/network-dns";
constexpr char kLock[] = "/data/igsi/network-dns.lock";
constexpr uint32_t kDefaultRoute = 1, kTransportKnown = 4, kCellular = 8, kCostKnown = 32,
                   kExpensive = 64;
constexpr uid_t kIdroidUid = 2900;

// The first record's address and flags; address 0 where there is none.
bool published(uint32_t* flags) {
    std::string v4;
    if (!android::base::ReadFileToString(kV4, &v4) || v4.size() < 16) return false;
    uint32_t words[4];
    memcpy(words, v4.data(), sizeof(words));
    *flags = ntohl(words[3]);
    return words[0] != 0;
}

void publishFile(const char* path, const std::string& content) {
    const std::string tmp = std::string(path) + ".cell";
    unlink(tmp.c_str());
    if (!android::base::WriteStringToFile(content, tmp, 0644, kIdroidUid, kIdroidUid) ||
        rename(tmp.c_str(), path) != 0) {
        ALOGW("%s: %s", path, strerror(errno));
        unlink(tmp.c_str());
    }
}

// ikernel trusts the files while someone holds this lock. igsi-wifi does; this is for where it
// does not run. Held only while the network is ours: igsi-wifi waits for it (wifid.cpp).
void lockPublication(bool hold) {
    static int fd = -1;
    if (!hold) {
        if (fd >= 0) close(fd);
        fd = -1;
        return;
    }
    if (fd < 0) fd = open(kLock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    fchown(fd, kIdroidUid, kIdroidUid);
    struct flock lock {};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    fcntl(fd, F_SETLK, &lock);
}

android::sp<INetd> netd() {
    return android::waitForService<INetd>(android::String16("netd"));
}

// The rule by which netd's default network takes unmarked sockets (wifid.cpp, defaultRule),
// after Wi-Fi's 31500: where both are there, Wi-Fi's is used. Known by its priority, so that
// one which a killed run left goes too.
constexpr char kRulePriority[] = "31600";

bool ip(std::vector<const char*> args) {
    args.insert(args.begin(), "ip");
    args.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        dup2(null, STDERR_FILENO);  // deleting until there is none ends in an error
        execv("/system/bin/ip", const_cast<char* const*>(args.data()));
        _exit(127);
    }
    int status = 0;
    return pid > 0 && waitpid(pid, &status, 0) == pid && status == 0;
}

void defaultRule(const std::string& ifname) {
    for (int i = 0; i < 8 && ip({"rule", "del", "priority", kRulePriority}); i++) {}
    const unsigned index = ifname.empty() ? 0 : if_nametoindex(ifname.c_str());
    if (!index) return;
    // netd numbers an interface's table from its index.
    const std::string table = std::to_string(1000 + index);
    if (!ip({"rule", "add", "from", "all", "fwmark", "0x0/0x10000", "iif", "lo", "lookup",
             table.c_str(), "priority", kRulePriority}))
        ALOGW("ip rule: failed");
}

void publish(const DataCall& c) {
    in_addr address{}, gateway{};
    inet_pton(AF_INET, c.address.c_str(), &address);
    inet_pton(AF_INET, c.gateway.c_str(), &gateway);
    const uint32_t mask = c.prefix ? htonl(~0u << (32 - c.prefix)) : 0;
    const uint32_t flags = htonl(kDefaultRoute | kCellular | kTransportKnown | kCostKnown |
                                 kExpensive | if_nametoindex(c.ifname.c_str()) << 8);
    std::string v4, dns;
    for (uint32_t word : {address.s_addr, mask, gateway.s_addr, flags})
        v4.append(reinterpret_cast<const char*>(&word), sizeof(word));
    for (const auto& server : c.dns) dns += server + "\n";
    if (otherNetworkUp()) return;  // Wi-Fi has come back meanwhile
    lockPublication(true);
    publishFile(kDns, dns);
    publishFile(kV4, v4);
}

}  // namespace

bool otherNetworkUp() {
    uint32_t flags = 0;
    return published(&flags) && !(flags & kCellular);
}

void netKeep(const DataCall& c) {
    uint32_t flags = 0;
    if (!published(&flags)) publish(c);
}

void netDown(const std::string& ifname) {
    defaultRule("");
    uint32_t flags = 0;
    // Only what was ours: Wi-Fi may have written its own by now.
    if (published(&flags) && (flags & kCellular)) {
        publishFile(kV4, "");
        publishFile(kDns, "");
    }
    lockPublication(false);
    auto n = netd();
    if (!n) return;
    n->networkDestroy(kNetId);
    if (!ifname.empty()) n->interfaceClearAddrs(ifname);
    // Where Wi-Fi came up while we did, ours may have been the default: netd has none now.
    if (otherNetworkUp()) n->networkSetDefault(kWifiNetId);
}

bool netUp(const DataCall& c) {
    auto n = netd();
    if (!n) return false;
    n->networkDestroy(kNetId);  // what an earlier run left

    // IPv4 only, as on Wi-Fi: no network is made for IPv6.
    android::base::WriteStringToFile("1", "/proc/sys/net/ipv6/conf/" + c.ifname + "/disable_ipv6");
    android::net::InterfaceConfigurationParcel iface;
    iface.ifName = c.ifname;
    iface.ipv4Addr = c.address;
    iface.prefixLength = c.prefix;
    iface.flags = {"up"};  // INetd::IF_STATE_UP
    auto s = n->interfaceSetCfg(iface);
    if (s.isOk() && c.mtu > 0) s = n->interfaceSetMtu(c.ifname, c.mtu);

    android::net::NativeNetworkConfig config;
    config.netId = kNetId;
    config.networkType = android::net::NativeNetworkType::PHYSICAL;
    config.permission = INetd::PERMISSION_NONE;
    if (s.isOk()) s = n->networkCreate(config);
    if (s.isOk()) s = n->networkAddInterface(kNetId, c.ifname);
    auto route = [&](const std::string& destination, const std::string& nextHop) {
        android::net::RouteInfoParcel r;
        r.destination = destination;
        r.ifName = c.ifname;
        r.nextHop = nextHop;
        return n->networkAddRouteParcel(kNetId, r);
    };
    // A gateway is reached by a route of its own.
    if (s.isOk() && !c.gateway.empty()) s = route(c.gateway + "/32", "");
    if (s.isOk()) s = route("0.0.0.0/0", c.gateway);
    if (s.isOk() && otherNetworkUp()) return false;  // connecting takes a while: Wi-Fi is back
    if (s.isOk()) s = n->networkSetDefault(kNetId);
    if (!s.isOk()) {
        ALOGE("netd: %s", s.toString8().c_str());
        return false;
    }
    defaultRule(c.ifname);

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
    p.servers = c.dns;
    p.transportTypes = {0 /* TRANSPORT_CELLULAR */};
    s = resolver->setResolverConfiguration(p);
    if (!s.isOk()) {
        ALOGE("resolver: %s", s.toString8().c_str());
        return false;
    }
    publish(c);
    return !otherNetworkUp();
}

}  // namespace igsi::cellular
