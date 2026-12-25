// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>

#include "../wifi/protocol.h"

using android::base::Split;

namespace igsi {
namespace {

constexpr uid_t kIdroidUid = 2900;
constexpr gid_t kInetGid = 3003;

std::string ask(const std::string& request) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{AF_UNIX, {}};
    memcpy(a.sun_path + 1, kSocket, strlen(kSocket));
    const socklen_t len = offsetof(sockaddr_un, sun_path) + 1 + strlen(kSocket);
    timeval timeout{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    std::string reply;
    const std::string line = request + "\n";
    // The name is anyone's to take while igsi-wifi is not up, and passwords go over it.
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), len) == 0 &&
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == 0 &&
        android::base::WriteFully(fd, line.data(), line.size())) {
        android::base::ReadFdToString(fd, &reply);
    }
    close(fd);
    return reply;
}

double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

}  // namespace

void wifiScan() {
    ask("SCAN");
}

std::vector<Network> wifiList() {
    std::vector<Network> out;
    for (const auto& l : Split(ask("LIST"), "\n")) {
        auto f = Split(l, "\t");
        if (f.size() != 5 || f[0] != "NET") continue;
        out.push_back({fromHex(f[4]), f[2], atoi(f[1].c_str()), f[3] == "1"});
    }
    std::sort(out.begin(), out.end(), [](const Network& a, const Network& b) {
        if (a.saved != b.saved) return a.saved;
        // By strength in coarse steps, so that the list does not shuffle at every scan.
        if (a.dbm / 15 != b.dbm / 15) return a.dbm > b.dbm;
        return a.ssid < b.ssid;
    });
    return out;
}

WifiStatus wifiStatus() {
    WifiStatus s;
    auto f = Split(android::base::Trim(ask("STATUS")), "\t");
    if (f.size() == 4 && f[0] == "STATE") {
        s.state = f[1];
        if (f[2] != "-") s.ssid = fromHex(f[2]);
        if (f[3] != "-") s.address = f[3];
    }
    return s;
}

bool wifiConnect(const std::string& ssid, const std::string& security, const std::string& pass) {
    return android::base::StartsWith(
            ask("CONNECT\t" + toHex(ssid) + "\t" + security + "\t" +
                (pass.empty() ? "-" : toHex(pass))),
            "OK");
}

void wifiForget(const std::string& ssid) {
    ask("FORGET\t" + toHex(ssid));
}

void Setup::start(const std::string& dir, const std::string& bin, const std::string& target) {
    // Testing only, on a debuggable build: the firmware from a server nearby instead of Apple's.
    const std::string url = android::base::GetBoolProperty("ro.debuggable", false)
                                    ? android::base::GetProperty("persist.igsi.ipsw_url", "")
                                    : "";
    std::vector<std::string> args = {"-dir", dir, "-bin", bin, "-target", target};
    if (!url.empty()) args.insert(args.end(), {"-url", url});
    run(bin + "/igsi-setup", args);
}

void Setup::jailbreak(const std::string& dir, const std::string& bin, const std::string& mode) {
    run(bin + "/igsi-setup", {"-dir", dir, "-bin", bin, "-jailbreak", mode});
}

void Setup::run(const std::string& program, const std::vector<std::string>& arguments) {
    stop();
    done = installing = false;
    error.clear();
    retry.clear();
    step.clear();
    have = total = stepDone = stepTotal = 0;  // not the last run's, perhaps another system's
    speed = 0;
    mSampleTime = 0;
    mBuffer.clear();
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC) != 0) return;
    mPid = fork();
    if (mPid == 0) {
        dup2(pipes[1], STDOUT_FILENO);
        const gid_t groups[] = {kInetGid};
        if (setgroups(1, groups) != 0 || setgid(kIdroidUid) != 0 || setuid(kIdroidUid) != 0) {
            _exit(126);
        }
        prctl(PR_SET_PDEATHSIG, SIGTERM);  // after setuid, which clears it
        std::vector<const char*> args = {program.c_str()};
        for (const auto& a : arguments) args.push_back(a.c_str());
        args.push_back(nullptr);
        execv(program.c_str(), const_cast<char* const*>(args.data()));
        _exit(127);
    }
    close(pipes[1]);
    mFd = pipes[0];
    fcntl(mFd, F_SETFL, O_NONBLOCK);
}

void Setup::stop() {
    if (mPid <= 0 && mFd < 0) return;
    if (mPid > 0) kill(mPid, SIGTERM);
    // What it says until it ends is still read: it may just be done. Putting the new root in
    // its place is not cut short.
    for (int i = 0; mFd >= 0 && (i < 50 || finishing()); i++) {
        poll();
        if (mFd >= 0) usleep(100000);
    }
    if (mPid > 0) {
        kill(mPid, SIGKILL);
        waitpid(mPid, nullptr, 0);
        mPid = -1;
    }
    if (mFd >= 0) close(mFd);
    mFd = -1;
    if (!done) error.clear();  // stopped, not failed
}

void Setup::poll() {
    if (mFd < 0) return;
    char buf[4096];
    ssize_t n;
    while ((n = read(mFd, buf, sizeof(buf))) > 0) {
        mBuffer.append(buf, n);
        size_t end;
        while ((end = mBuffer.find('\n')) != std::string::npos) {
            line(mBuffer.substr(0, end));
            mBuffer.erase(0, end + 1);
        }
    }
    if (n == 0) {
        if (mPid > 0) waitpid(mPid, nullptr, 0);  // -1, a failed fork, would wait for any child
        mPid = -1;
        close(mFd);
        mFd = -1;
        if (!done && error.empty()) error = "Setup stopped unexpectedly.";
    }
}

void Setup::line(const std::string& l) {
    const auto space = l.find(' ');
    const std::string word = l.substr(0, space);
    const std::string rest = space == std::string::npos ? "" : l.substr(space + 1);
    if (word == "download") {
        sscanf(rest.c_str(), "%lld %lld", &have, &total);
        retry.clear();
        step.clear();  // a member was checked, the next is on its way
        const double t = now();
        if (mSampleTime == 0) {
            mSampleTime = t;
            mSampleBytes = have;
        } else if (t - mSampleTime >= 1) {
            const double rate = std::max(0.0, (have - mSampleBytes) / (t - mSampleTime));
            speed = speed == 0 ? rate : 0.8 * speed + 0.2 * rate;
            mSampleTime = t;
            mSampleBytes = have;
        }
    } else if (word == "retry") {
        retry = rest.substr(rest.find(' ') + 1);
        speed = 0;
    } else if (word == "verify") {
        step = "verify";
    } else if (word == "step") {
        installing = true;
        step = rest;
        stepDone = stepTotal = 0;
    } else if (word == "progress") {
        sscanf(rest.c_str(), "%lld %lld", &stepDone, &stepTotal);
    } else if (word == "error") {
        error = rest;
    } else if (word == "done") {
        done = true;
    }
}

}  // namespace igsi
