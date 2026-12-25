// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-location: the phone's GNSS receiver for iOS, without the framework. It does what
// iDroid's LocationLink.java does: each fix goes to ikernel as an 'IDLC' record over the
// battery link, which igsi-battery holds and passes it on (battery/relay.h), and iDroid's
// idroid-location in iOS hands it to locationd. The receiver runs only while logic.h says
// so; whether iOS wants fixes comes from ikernel, where it has patches/idroid/location.patch.
//   persist.igsi.location=0       never
//   (unset)                       while iOS wants fixes and its screen is on: never without the patch
//   persist.igsi.location=1       also where iOS cannot say (no patch): whenever its screen is on
//   persist.igsi.location=always  whenever iOS runs
// The time the HAL asks for comes from an NTP server, as system_server's does.
//
//   igsi-location SOCKET     serve (SOCKET: ikernel's --location-wanted-socket)
//   igsi-location --test N   run the receiver for N seconds; prints accuracy, never position
//
// Coordinates go to no log and no file.

#define LOG_TAG "igsi-location"

#include <arpa/inet.h>
#include <log/log.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "../battery/relay.h"
#include "hal.h"

namespace {

using namespace igsi::location;
static_assert(kFixMagic == igsi::kLocationRecord);

// Set while the receiver runs: a restart of ours must not leave it on.
constexpr char kRunning[] = "igsi.location.running";
constexpr char kNtpServer[] = "time.android.com";  // AOSP's config_ntpServers
// Before stopping: after iOS wants nothing, in case it asks again at once; else (screen off,
// switched off) just past a flicker.
constexpr int64_t kIdleLingerMs = 15000, kOffLingerMs = 5000;
constexpr int64_t kNtpAgeMs = 24 * 3600 * 1000LL;

int64_t elapsedMs() { return boottimeNs() / 1000000; }

std::string property(const char* name) {
    char value[PROP_VALUE_MAX] = "";
    __system_property_get(name, value);
    return value;
}

// SNTP (RFC 4330): the server's time at the answer, and how far off it may be.
bool ntpTime(int64_t* utcMs, int64_t* atElapsedMs, int* uncertaintyMs) {
    addrinfo hints = {}, *found = nullptr;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(kNtpServer, "123", &hints, &found) != 0) return false;
    bool ok = false;
    const int fd = socket(found->ai_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && connect(fd, found->ai_addr, found->ai_addrlen) == 0) {
        uint8_t packet[48] = {0x23}, cookie[8];  // version 4, client
        arc4random_buf(cookie, sizeof cookie);  // our "time", which the answer has to repeat
        memcpy(packet + 40, cookie, sizeof cookie);
        const int64_t sent = elapsedMs();
        pollfd p = {fd, POLLIN, 0};
        if (send(fd, packet, sizeof packet, 0) == sizeof packet && poll(&p, 1, 5000) == 1 &&
            recv(fd, packet, sizeof packet, 0) == sizeof packet && (packet[0] & 7) == 4 &&
            packet[1] != 0 && !memcmp(packet + 24, cookie, sizeof cookie)) {
            const int64_t received = elapsedMs();
            uint32_t seconds, fraction;
            memcpy(&seconds, packet + 40, 4);
            memcpy(&fraction, packet + 44, 4);
            seconds = ntohl(seconds);
            if (seconds) {
                *utcMs = (static_cast<int64_t>(seconds) - 2208988800LL) * 1000 +
                         ((static_cast<int64_t>(ntohl(fraction)) * 1000) >> 32);
                *atElapsedMs = received;
                *uncertaintyMs = static_cast<int>((received - sent) / 2 + 1);
                ok = true;
            }
        }
    }
    if (fd >= 0) close(fd);
    freeaddrinfo(found);
    return ok;
}

class Receiver final : public Listener {
  public:
    Receiver() : mWake(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}

    // Readable when there is a new fix.
    int fd() const { return mWake; }

    void onFix(const Fix& fix) override {
        Record record;
        if (!makeRecord(fix, &record)) return;
        {
            std::lock_guard<std::mutex> hold(mLock);
            mFix = record;
            mFresh = true;
        }
        eventfd_write(mWake, 1);
    }

    void onTimeRequest() override { injectTime(); }

    bool takeFix(Record* out) {
        eventfd_t n;
        eventfd_read(mWake, &n);
        std::lock_guard<std::mutex> hold(mLock);
        if (!mFresh) return false;
        mFresh = false;
        *out = mFix;
        return true;
    }

    // False if there is no HAL: asked once.
    bool open() {
        if (mGnss || mTried) return mGnss != nullptr;
        mTried = true;
        std::unique_ptr<Gnss> gnss = openGnss(this);
        if (!gnss) ALOGW("no usable GNSS HAL");
        std::lock_guard<std::mutex> hold(mTimeLock);  // injectTime's thread reads it
        mGnss = std::move(gnss);
        return mGnss != nullptr;
    }

    void set(bool run) {
        if (run == mRunning || !open()) return;
        if (run) {
            __system_property_set(kRunning, "1");  // first: we may be killed in between
            if (!mGnss->start()) {
                __system_property_set(kRunning, "0");
                return;
            }
            injectTime();
        } else {
            mGnss->stop();
            __system_property_set(kRunning, "0");
        }
        mRunning = run;
        ALOGI("receiver %s", run ? "on" : "off");
    }

    bool running() const { return mRunning; }

    // Stops a receiver that an earlier igsi-location left on.
    void stopLeftover() {
        if (property(kRunning) != "1" || !open()) return;
        mGnss->stop();
        __system_property_set(kRunning, "0");
    }

  private:
    // On its own thread: the network may take its time, and the HAL's callback must not.
    void injectTime() {
        if (mAsking.exchange(true)) return;
        std::thread([this] {
            std::lock_guard<std::mutex> hold(mTimeLock);
            if (!mUtcMs || elapsedMs() - mAtMs > kNtpAgeMs) {
                if (!ntpTime(&mUtcMs, &mAtMs, &mUncertaintyMs)) mUtcMs = 0;
            }
            // Without one the receiver takes the time from the satellites.
            if (mUtcMs && mGnss) mGnss->injectTime(mUtcMs, mAtMs, mUncertaintyMs);
            mAsking = false;
        }).detach();
    }

    const int mWake;
    std::unique_ptr<Gnss> mGnss;
    bool mTried = false, mRunning = false;
    std::mutex mLock;  // the fix
    Record mFix = {};
    bool mFresh = false;
    std::mutex mTimeLock;
    std::atomic<bool> mAsking{false};
    int64_t mUtcMs = 0, mAtMs = 0;
    int mUncertaintyMs = 0;
};

// ikernel serves as our own user; anyone else on its path is not it.
int connectLink(const char* path) {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (strlcpy(addr.sun_path, path, sizeof(addr.sun_path)) >= sizeof(addr.sun_path)) exit(2);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    ucred peer = {};
    socklen_t len = sizeof(peer);
    if (fd >= 0 && connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == getuid())
        return fd;
    if (fd >= 0) close(fd);
    return -1;
}

int serve(const char* path) {
    // Never destroyed: the HAL's threads hold it.
    Receiver* receiver = new Receiver();
    receiver->stopLeftover();
    // To igsi-battery, one whole record a datagram.
    sockaddr_un relay;
    const socklen_t relayLen = igsi::linkAddress(&relay);
    const int out = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (out < 0) return 1;
    int link = -1;  // ikernel's: never there without the patch
    State state;
    size_t have = 0;
    Wanted message;
    int64_t idleSince = 0;
    while (true) {
        state.linked = property("init.svc.igsi-kernel") == "running";
        if (state.linked && link < 0) {
            link = connectLink(path);
            have = 0;
            state.wanted = -1;  // a new system has not said
        }
        state.system = property("persist.igsi.system");
        state.screen = property("igsi.screen");
        state.pref = property("persist.igsi.location");
        if (shouldRun(state)) {
            idleSince = 0;
            receiver->set(true);
        } else if (receiver->running()) {
            if (!idleSince) idleSince = elapsedMs();
            const bool off = state.screen == "0" || state.pref == "0";
            if (!state.linked || elapsedMs() - idleSince >= (off ? kOffLingerMs : kIdleLingerMs))
                receiver->set(false);
        }

        // A second is how late we see a property change.
        pollfd fds[] = {{link, POLLIN, 0}, {receiver->fd(), POLLIN, 0}};
        if (poll(fds, 2, 1000) <= 0) continue;
        if (fds[0].revents) {
            const ssize_t got =
                    recv(link, reinterpret_cast<uint8_t*>(&message) + have, sizeof message - have, 0);
            if (got <= 0) {
                close(link);
                link = -1;
                state.wanted = -1;
            } else if ((have += got) == sizeof message) {
                have = 0;
                if (message.magic == kWantedMagic) state.wanted = message.wanted;
            }
        }
        Record record;
        if (fds[1].revents && receiver->takeFix(&record) && receiver->running()) {
            // No igsi-battery just now: the next fix will do.
            sendto(out, &record, sizeof record, MSG_DONTWAIT | MSG_NOSIGNAL,
                   reinterpret_cast<const sockaddr*>(&relay), relayLen);
        }
    }
}

int test(int seconds) {
    Receiver* receiver = new Receiver();
    if (!receiver->open()) {
        puts("no GNSS HAL");
        return 1;
    }
    receiver->set(true);
    if (!receiver->running()) {
        puts("the receiver did not start");
        return 1;
    }
    const int64_t begin = elapsedMs();
    int fixes = 0;
    while (elapsedMs() - begin < seconds * 1000LL) {
        pollfd p = {receiver->fd(), POLLIN, 0};
        Record record;
        if (poll(&p, 1, 500) == 1 && receiver->takeFix(&record)) {
            printf("fix %d after %lld ms: accuracy %.0f m\n", ++fixes,
                   static_cast<long long>(elapsedMs() - begin),
                   record.report.fix.horizontal_accuracy);
            fflush(stdout);
        }
    }
    receiver->set(false);
    printf("%d fixes\n", fixes);
    return fixes ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && !strcmp(argv[1], "--test")) return test(atoi(argv[2]));
    if (argc != 2 || argv[1][0] == '-') {
        fprintf(stderr, "usage: igsi-location SOCKET | --test SECONDS\n");
        return 2;
    }
    return serve(argv[1]);
}
