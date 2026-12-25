// SPDX-License-Identifier: GPL-3.0-or-later
// The UI's two helpers: the Wi-Fi daemon and the firmware setup program.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

namespace igsi {

struct Network {
    std::string ssid, security;
    int dbm = 0;
    bool saved = false;
};

struct WifiStatus {
    std::string state = "off", ssid, address;
};

void wifiScan();
std::vector<Network> wifiList();
WifiStatus wifiStatus();
bool wifiConnect(const std::string& ssid, const std::string& security, const std::string& pass);
void wifiForget(const std::string& ssid);

// igsi-setup, run as iDroid's user, and what it has said so far.
class Setup {
public:
    ~Setup() { stop(); }
    // `dir` is the system's own directory, `target` its key (systems.h).
    void start(const std::string& dir, const std::string& bin, const std::string& target);
    // igsi-setup -jailbreak `mode` (setup/jailbreak.go).
    void jailbreak(const std::string& dir, const std::string& bin, const std::string& mode);
    void stop();  // the download goes on from here next time
    void poll();

    bool running() const { return mPid > 0; }
    // The new root is being put in its place: over soon, and not to be stopped.
    bool finishing() const { return running() && step == "finish"; }
    bool done = false;
    bool installing = false;
    std::string error, retry, step;
    long long have = 0, total = 0;
    long long stepDone = 0, stepTotal = 0;
    double speed = 0;  // bytes a second

private:
    void run(const std::string& program, const std::vector<std::string>& args);
    void line(const std::string& l);
    pid_t mPid = -1;
    int mFd = -1;
    std::string mBuffer;
    long long mSampleBytes = 0;
    double mSampleTime = 0;
};

}  // namespace igsi
