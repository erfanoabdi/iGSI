// SPDX-License-Identifier: GPL-3.0-or-later

// igsi-cellular: the SIM cards without the Android framework. It asks the radio HAL what iDroid's
// CellularLink.java asks TelephonyManager, and sends the same record to ikernel (through
// igsi-battery, battery/relay.h) for guest/cellular's daemon to show in iOS's status bar. With
// mobile data turned on it also connects, while there is no Wi-Fi: netd's default network is
// then the SIM card's, and iOS uses it as any other.
//
// It is also the modem iOS's CommCenter drives (modem/): registration, messages and calls go
// between it and the radio HAL, and iOS reads the card's files through it. A PIN or PUK goes to
// the card only as the user typed it into iOS: once, never stored, never logged. A call's sound
// stays in the vendor's audio path, which igsi-audio-services (audio/) switches on while
// igsi.call says there is one.
//
//   persist.igsi.cellular.roaming=1  ... while roaming too
//   persist.igsi.cellular.slot=2     ... over the second SIM card, not the first
//   persist.igsi.cellular.apn=NAME   ... through this APN, not the one of /product/etc
//
//   igsi-cellular --print            the status records to stdout instead, and never mobile data;
//                                    with the service stopped: the HAL answers one client
//
// Mobile data is only for iOS: none while Recovery runs, whose downloads are large. iOS's
// Cellular Data switch, APN and data line are followed once its modem has said them
// (modem/data.h); until then it is on, over the APN of /product/etc. It never
// moves to the other card by itself, and a locked card has none until iOS has unlocked it.
//
// Nothing that identifies a card or its user is logged or written down.

#define LOG_TAG "igsi-cellular"

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android/binder_process.h>
#include <arpa/inet.h>
#include <log/log.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <optional>

#include "../battery/relay.h"
#include "modem/server.h"
#include "net.h"
#include "radio.h"

using android::base::GetBoolProperty;
using android::base::GetIntProperty;
using android::base::GetProperty;
using android::base::SetProperty;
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

bool apnFor(Radio& radio, int slot, Apn* out) {
    const std::string name = GetProperty("persist.igsi.cellular.apn", "");
    if (!name.empty()) {
        *out = {name, "", "", 0, true};
        return true;
    }
    const std::string plmn = radio.plmn(slot);
    if (plmn.empty()) return false;
    for (const char* path : {"/product/etc/apns-conf.xml", "/system/etc/apns-conf.xml",
                             "/vendor/etc/apns-conf.xml"}) {
        std::string xml;
        if (android::base::ReadFileToString(path, &xml) && selectApn(parseApns(xml), plmn, out))
            return true;
    }
    return false;
}

// For audio/, which switches the phone to a call's sound.
void setInCall(bool in) {
    static int said = -1;
    if (in != said) {
        // A call starts and ends unmuted: CommCenter's next mute says otherwise.
        if (!in) SetProperty("igsi.call.mute", "0");
        SetProperty("igsi.call", in ? "1" : "0");
    }
    said = in;
    // The CPU stays up: iOS is what runs the call. Ends by itself should this process.
    if (in) android::base::WriteStringToFile("igsi-call 15000000000", "/sys/power/wake_lock");
}

void send(int fd, const Record& r) {
    sockaddr_un a;
    const socklen_t len = igsi::linkAddress(&a);
    // Nothing is listening between two systems: the next one gets the next record.
    sendto(fd, &r, sizeof(r), MSG_NOSIGNAL | MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a), len);
}

// The data call there is, "SLOT CID INTERFACE": for the next run, should this one be killed.
constexpr char kCall[] = "igsi.cellular.call";

uint32_t ipv4(const std::string& s) {
    in_addr a{};
    return inet_pton(AF_INET, s.c_str(), &a) == 1 ? ntohl(a.s_addr) : 0;
}

// The data call, and the network it is made: the call follows what iOS asks for, the network
// only while there is no Wi-Fi.
struct Data {
    bool up = false;         // a data call of the radio's
    bool published = false;  // ... and it is Android's network, and iOS's
    int slot = 0;
    DataCall call;
    Apn apn;
    time_t otherSeen = now(), retryAt = 0;
    int retry = kRetryMin;
    uint32_t seen = 0;            // of DataWish::seq
    std::optional<Apn> iosApn[kSims];  // what iOS last connected with
    igsi::modem::DataLink link;

    void end(Radio& radio) {
        if (up) ALOGI("mobile data off");
        netDown(call.ifname);
        radio.stopData(slot, call.cid);
        SetProperty(kCall, "");
        up = published = false;
    }

    void stop(Radio& radio) {
        if (up) end(radio);
    }

    // Ends what an earlier run left connected.
    void endLeftover(Radio& radio) {
        char ifname[32] = "";
        if (sscanf(GetProperty(kCall, "").c_str(), "%d %d %31s", &slot, &call.cid, ifname) != 3)
            return;
        call.ifname = ifname;
        if (slot >= 0 && slot < radio.slots()) end(radio);
    }

    // Not to hammer the network with what it turns down.
    void later() {
        retryAt = now() + retry;
        retry = std::min(retry * 2, kRetryMax);
    }

    void step(Radio& radio, const SimState* sims, const igsi::modem::DataWish& wish,
              bool inCall) {
        const bool other = otherNetworkUp();
        if (other) otherSeen = now();
        const bool alone = !other && now() - otherSeen >= kWithoutOther;
        const bool fresh = wish.seq != seen;  // iOS has just asked for a connection
        // Not begun in a call: setting it up may take long, with nothing looking at the call.
        // What iOS asks for then stays unanswered until the call ends.
        if (up || !inCall) seen = wish.seq;
        for (int i = 0; i < kSims; i++)
            if (!sims[i].present) iosApn[i].reset();

        const bool roamingToo = GetBoolProperty("persist.igsi.cellular.roaming", false);
        const int want = wantedSlot({sims[0].present, sims[1].present},
                                    GetIntProperty("persist.igsi.cellular.slot", 0), wish.held,
                                    wish.slot, wish.line);
        const bool wanted = GetProperty("init.svc.igsi-kernel", "") == "running" &&
                            want >= 0 && want < radio.slots() && radio.canData(want) &&
                            sims[want].present &&
                            dataAllowed(wish.enabled[want], wish.held, wish.roaming, roamingToo,
                                        sims[want].roaming);
        std::optional<Apn> asked;
        if (wish.held && !wish.apn.apn.empty()) {
            const auto& a = wish.apn;
            asked = Apn{a.apn, a.user, a.password, a.auth ? a.auth : a.user.empty() ? 0 : 3, true};
        } else if (wanted) {
            asked = iosApn[want];
        }
        if (!GetProperty("persist.igsi.cellular.apn", "").empty()) asked.reset();  // apnFor's

        if (up && (!wanted || want != slot || (other && !wish.held) ||
                   (asked && !sameApn(*asked, apn)) || !radio.dataAlive(slot, call.cid)))
            end(radio);
        if (!up && wanted && !inCall && sims[want].dataRegistered && (wish.held || alone) &&
            (fresh || now() >= retryAt)) {
            Apn with;
            if (asked)
                with = *asked;
            if (!asked && !apnFor(radio, want, &with)) {
                ALOGW("no APN for this SIM card: set persist.igsi.cellular.apn");
                later();
            } else if (radio.startData(want, sims[want], with,
                                       roamingToo || (wish.held && wish.roaming), &call)) {
                slot = want;
                apn = with;
                up = true;
                SetProperty(kCall, std::to_string(slot) + " " + std::to_string(call.cid) + " " +
                                           call.ifname);
                if (wish.held && !wish.apn.apn.empty()) iosApn[slot] = with;
            } else {
                later();
            }
        }
        if (up) {
            if (other) {
                if (published) netDown(call.ifname);
                published = false;
            } else if (published) {
                netKeep(call);
            } else if (alone) {
                if (netUp(call)) {
                    ALOGI("mobile data on %s", call.ifname.c_str());
                    published = true;
                    retry = kRetryMin;
                } else if (otherNetworkUp()) {
                    netDown(call.ifname);  // Wi-Fi came back meanwhile: the call stays
                } else {
                    end(radio);
                    later();
                }
            }
        }

        link = {};
        link.seq = seen;
        if (!up) return;
        link.up = true;
        link.slot = slot;
        link.apn = apn.apn;
        link.address = ipv4(call.address);
        link.gateway = ipv4(call.gateway);
        for (const auto& server : call.dns) link.dns.push_back(ipv4(server));
        link.prefix = call.prefix;
        link.mtu = call.mtu;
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
    sigaddset(&stop, SIGUSR1);  // the HAL has something new: look now
    sigprocmask(SIG_BLOCK, &stop, nullptr);

    static const Events events = {
            [] { kill(getpid(), SIGUSR1); },
            [](int slot, std::vector<uint8_t> pdu) {
                igsi::modem::incomingSms(slot, std::move(pdu));
            },
    };
    if (!print) {
        netDown("");  // what a run that was killed left; before waiting for the HAL
        setInCall(false);
    }
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    std::unique_ptr<Radio> radio = aidlRadio(&events);
    const char* kind = "AIDL";
    if (!radio) {
        radio = hidlRadio(&events);
        kind = "HIDL";
    }
    if (!radio) {
        ALOGE("no radio HAL");
        if (!print) igsi::modem::start();
        sigdelset(&stop, SIGUSR1);
        int signal;
        sigwait(&stop, &signal);  // ending would only have init start us again
        return 0;
    }
    ALOGI("radio HAL %s, %d slot(s)", kind, radio->slots());
    if (!print) {
        igsi::modem::setBackend(radio.get());
        igsi::modem::setWake(events.changed);
        igsi::modem::setMuteListener(
                [](bool muted) { SetProperty("igsi.call.mute", muted ? "1" : "0"); });
        igsi::modem::start();
    }

    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    bool powered[kSims] = {};
    SimState sims[kSims];
    bool known[kSims] = {};
    igsi::modem::Phone last_phone;
    Data data;
    if (!print) data.endLeftover(*radio);
    Record last = {};
    time_t sent = 0;
    int silent = 0;
    // The modem iOS sees is this one (modem/): asked until the HAL has said it all.
    igsi::modem::Identity identity;
    bool identified = false;

    while (true) {
        for (int i = 0; i < radio->slots(); i++) {
            SimState s;
            const bool got = radio->read(i, &s);
            // Only for a card, which is seen with the radio off too, when the rest may fail.
            if (s.present && !powered[i]) powered[i] = radio->powerOn(i);
            if (got) {
                sims[i] = s;
                known[i] = true;
                silent = 0;
            } else if (++silent > 12) {
                data.stop(*radio);
                if (!print) setInCall(false);
                return 1;  // a HAL that died: init starts us again
            }
        }
        if (!print) {
            bool inCall = false;
            for (int i = 0; i < radio->slots(); i++) {
                for (const auto& c : sims[i].calls) inCall |= callHasSound(c.state);
            }
            static bool wasInCall = false;
            // The modem's mute must not outlive its call.
            if (wasInCall && !inCall) {
                for (int i = 0; i < radio->slots(); i++) radio->setMute(i, false);
            }
            wasInCall = inCall;
            setInCall(inCall);
            data.step(*radio, sims, igsi::modem::dataWish(), inCall);
            igsi::modem::Phone phone;
            for (int i = 0; i < radio->slots(); i++) {
                const SimState& s = sims[i];
                phone.slots[i] = {known[i], s.present, s.registered, s.dataRegistered, s.roaming,
                                  s.rat,    s.mcc,     s.mnc,        s.carrier,        s.rssi,
                                  s.rsrp,   s.rsrq,    s.calls,
                                  s.apps,   s.gsmApp,  s.cdmaApp,    s.universalPin};
            }
            phone.data = data.link;
            // A phone with one slot has no card in the other.
            for (int i = radio->slots(); i < kSims; i++) phone.slots[i].known = true;
            if (phone != last_phone) igsi::modem::setPhone(last_phone = phone);
        }
        if (!print && !identified) {
            identified = true;
            for (int i = 0; i < radio->slots(); i++) {
                std::string firmware;
                identified &= radio->identity(i, &firmware, &identity.imei[i], &identity.svn[i]);
                if (i == 0) identity.firmware = firmware;
            }
            igsi::modem::setIdentity(identity);
            if (identified) ALOGI("the modem's firmware and IMEIs read");
        }

        Record r = {};
        r.magic = igsi::kSimRecord;
        int out = 0;
        for (int i = 0; i < radio->slots(); i++) {
            if (!sims[i].present) continue;  // the first card there is goes first
            Sim& sim = r.sims[out++];
            sim.status = sims[i].registered ? kStatusConnected : kStatusNoService;
            sim.bars = sims[i].bars;
            // iOS names the network of the card its data goes over, and none on Wi-Fi.
            sim.type = data.published && data.slot == i ? networkType(sims[i].rat) : 0;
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
        const int signal = sigtimedwait(&stop, nullptr, &wait);
        if (signal > 0 && signal != SIGUSR1) break;
    }
    data.stop(*radio);
    if (!print) setInCall(false);
    Record none = {};
    none.magic = igsi::kSimRecord;
    if (!print) send(fd, none);
    return 0;
}
