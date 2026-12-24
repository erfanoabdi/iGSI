// SPDX-License-Identifier: GPL-3.0-or-later

// igsi-cellular: the SIM cards without the Android framework. It asks the radio HAL what iDroid's
// CellularLink.java asks TelephonyManager, and sends the same record to ikernel (through
// igsi-battery, battery/relay.h) for guest/cellular's daemon to show in iOS's status bar. With
// mobile data turned on it also connects, while there is no Wi-Fi: netd's default network is
// then the SIM card's, and iOS uses it as any other. iOS itself has no modem: no calls, no SMS.
//
//   persist.igsi.cellular=1          status (init.rc starts this; the radio is powered on)
//   persist.igsi.cellular.data=1     mobile data too (HAL in AIDL)
//   persist.igsi.cellular.roaming=1  ... while roaming too
//   persist.igsi.cellular.slot=2     ... over the second SIM card (else the first that has service)
//   persist.igsi.cellular.apn=NAME   ... through this APN, not the one of /product/etc
//
//   igsi-cellular [--print]          --print: the status records to stdout instead of the link
//
// Nothing that identifies a card or its user is logged or written down.

#define LOG_TAG "igsi-cellular"

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android/binder_process.h>
#include <log/log.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>

#include <algorithm>

#include "../battery/relay.h"
#include "net.h"
#include "radio.h"

using android::base::GetBoolProperty;
using android::base::GetIntProperty;
using android::base::GetProperty;
using namespace igsi::cellular;

namespace {

constexpr int kPeriod = 5;  // seconds
constexpr int kWithoutOther = 15;  // seconds without Wi-Fi before mobile data: it joins at boot
constexpr int kRetryMin = 30, kRetryMax = 600;

time_t now() {
    timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec;
}

bool apnFor(const std::string& plmn, Apn* out) {
    const std::string name = GetProperty("persist.igsi.cellular.apn", "");
    if (!name.empty()) {
        *out = {name, "", "", 0, true};
        return true;
    }
    for (const char* path : {"/product/etc/apns-conf.xml", "/system/etc/apns-conf.xml",
                             "/vendor/etc/apns-conf.xml"}) {
        std::string xml;
        if (android::base::ReadFileToString(path, &xml) && selectApn(parseApns(xml), plmn, out))
            return true;
    }
    return false;
}

void send(int fd, const Record& r) {
    sockaddr_un a;
    const socklen_t len = igsi::linkAddress(&a);
    // Nothing is listening between two systems: the next one gets the next record.
    sendto(fd, &r, sizeof(r), MSG_NOSIGNAL | MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a), len);
}

struct Data {
    bool up = false;
    int slot = 0;
    DataCall call;
    time_t otherSeen = now(), retryAt = 0;
    int retry = kRetryMin;

    void stop(Radio& radio) {
        if (!up) return;
        ALOGI("mobile data off");
        netDown(call.ifname);
        radio.stopData(slot, call.cid);
        up = false;
    }

    void step(Radio& radio, const SimState* sims) {
        const bool other = otherNetworkUp();
        if (other) otherSeen = now();
        const bool roamingToo = GetBoolProperty("persist.igsi.cellular.roaming", false);
        int want = GetIntProperty("persist.igsi.cellular.slot", 0) - 1;
        for (int i = 0; want < 0 && i < radio.slots(); i++) {
            if (sims[i].present && sims[i].registered) want = i;
        }
        const bool wanted = GetBoolProperty("persist.igsi.cellular.data", false) &&
                            radio.canData() && want >= 0 && want < radio.slots() &&
                            sims[want].present && (!sims[want].roaming || roamingToo);
        if (up) {
            if (!wanted || want != slot || other || !radio.dataAlive(slot, call.cid))
                stop(radio);
            else
                netKeep(call);
            return;
        }
        if (!wanted || !sims[want].registered || now() - otherSeen < kWithoutOther || now() < retryAt)
            return;
        Apn apn;
        if (!apnFor(sims[want].plmn, &apn)) {
            ALOGW("no APN for this SIM card: set persist.igsi.cellular.apn");
        } else if (radio.startData(want, sims[want], apn, roamingToo, &call)) {
            if (netUp(call)) {
                ALOGI("mobile data on %s", call.ifname.c_str());
                up = true;
                slot = want;
                retry = kRetryMin;
                return;
            }
            netDown(call.ifname);
            radio.stopData(want, call.cid);
        }
        // Not to hammer the network with what it turns down.
        retryAt = now() + retry;
        retry = std::min(retry * 2, kRetryMax);
    }
};

}  // namespace

int main(int argc, char** argv) {
    const bool print = argc > 1 && !strcmp(argv[1], "--print");

    // Blocked here, before any thread: taken between two rounds below.
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGTERM);
    sigaddset(&stop, SIGINT);
    sigprocmask(SIG_BLOCK, &stop, nullptr);

    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    std::unique_ptr<Radio> radio = aidlRadio();
    const char* kind = "AIDL";
    if (!radio) {
        radio = hidlRadio();
        kind = "HIDL, status only";
    }
    if (!radio) {
        ALOGE("no radio HAL");
        int signal;
        sigwait(&stop, &signal);  // ending would only have init start us again
        return 0;
    }
    ALOGI("radio HAL %s, %d slot(s)", kind, radio->slots());

    netDown("");  // what a run that was killed left
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    bool powered[kSims] = {};
    SimState sims[kSims];
    Data data;
    Record last = {};
    time_t sent = 0;
    int silent = 0;

    while (true) {
        for (int i = 0; i < radio->slots(); i++) {
            if (!powered[i]) powered[i] = radio->powerOn(i);
            SimState s;
            if (radio->read(i, &s)) {
                sims[i] = s;
                silent = 0;
            } else if (++silent > 12) {
                return 1;  // a HAL that died: init starts us again
            }
        }
        data.step(*radio, sims);

        Record r = {};
        r.magic = igsi::kSimRecord;
        int out = 0;
        for (int i = 0; i < radio->slots(); i++) {
            if (!sims[i].present) continue;  // the first card there is goes first
            Sim& sim = r.sims[out++];
            sim.status = sims[i].registered ? kStatusConnected : kStatusNoService;
            sim.bars = sims[i].bars;
            // iOS names the network of the card its data goes over, and none on Wi-Fi.
            sim.type = data.up && data.slot == i ? networkType(sims[i].rat) : 0;
            putCarrier(sims[i].carrier, sim.carrier);
        }
        if (memcmp(&r, &last, sizeof(r)) || now() - sent >= 60) {
            if (print) {
                for (const Sim& s : r.sims)
                    printf("[status %d bars %d type %d \"%s\"] ", s.status, s.bars, s.type, s.carrier);
                printf("\n");
                fflush(stdout);
            } else {
                send(fd, r);
            }
            last = r;
            sent = now();
        }

        const timespec wait = {kPeriod, 0};
        if (sigtimedwait(&stop, nullptr, &wait) > 0) break;
    }
    data.stop(*radio);
    Record none = {};
    none.magic = igsi::kSimRecord;
    if (!print) send(fd, none);
    return 0;
}
