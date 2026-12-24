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

#include "net.h"

namespace igsi::cellular {
namespace {

using android::net::INetd;

constexpr int kNetId = 101;  // Wi-Fi's is 100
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
// does not run.
void lockPublication() {
    static int fd = -1;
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

// The rule by which netd's default network takes unmarked sockets (wifid.cpp, defaultRule).
void defaultRule(const std::string& ifname) {
    static std::string current;
    auto run = [](const char* op, const std::string& table) {
        const pid_t pid = fork();
        if (pid == 0) {
            execl("/system/bin/ip", "ip", "rule", op, "from", "all", "fwmark", "0x0/0x10000", "iif",
                  "lo", "lookup", table.c_str(), "priority", "31500", nullptr);
            _exit(127);
        }
        int status = 0;
        if (pid < 0 || waitpid(pid, &status, 0) != pid || status != 0)
            ALOGW("ip rule %s %s: failed", op, table.c_str());
    };
    if (!current.empty()) run("del", current);
    // netd numbers an interface's table from its index.
    current = ifname.empty() ? "" : std::to_string(1000 + if_nametoindex(ifname.c_str()));
    if (!current.empty()) run("add", current);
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
    lockPublication();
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
        publishFile(kDns, "");
        publishFile(kV4, "");
    }
    auto n = netd();
    if (!n) return;
    n->networkDestroy(kNetId);
    if (!ifname.empty()) n->interfaceClearAddrs(ifname);
}

bool netUp(const DataCall& c) {
    auto n = netd();
    if (!n) return false;
    n->networkDestroy(kNetId);  // what an earlier run left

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
    return true;
}

}  // namespace igsi::cellular
