// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-haptics: iOS's haptics on the device's motor, without the framework. The far end of
// ikernel's actuator socket, as iDroid's app is it (HapticLink.java, Haptics.java): iOS's side
// writes the actuator's waveform (16-bit, 48 kHz, one channel) to /dev/idroid-haptic, ikernel
// connects that to haptic.sock beside the root, the events in it are found (detector.h) and
// played on the vibrator HAL (AIDL; Android 17 has no HIDL vibrator interface left).
//
//   igsi-haptics           serve
//   igsi-haptics --test    print what the motor can do, then tap three times and buzz

#define LOG_TAG "igsi-haptics"

#include <aidl/android/hardware/vibrator/IVibrator.h>
#include <android/binder_manager.h>
#include <log/log.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include "detector.h"

using aidl::android::hardware::vibrator::CompositeEffect;
using aidl::android::hardware::vibrator::CompositePrimitive;
using aidl::android::hardware::vibrator::Effect;
using aidl::android::hardware::vibrator::EffectStrength;
using aidl::android::hardware::vibrator::IVibrator;

namespace {

constexpr char kSocket[] = "/data/igsi/haptic.sock";  // beside the root: where ikernel looks
// Written by iDroid's daemon in iOS once SpringBoard is up; igsi-boot removes the last boot's.
constexpr char kHomeReady[] = "/data/igsi/root/private/var/idroid/home-ready";
constexpr int kRate = 48000;
constexpr int kStoppedMs = 100;  // without a record: iOS stopped the actuator
constexpr int kStartedS = 3;     // of the Home Screen: iOS has started
constexpr int kLongMs = 10000;   // a vibration's pulse, renewed before it ends
constexpr float kSharpHz = 180;  // iOS's taps above this are sharp ones

int64_t nowMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// The strength played for one iOS asks for. iOS's light taps (the keyboard's, a switch's) are
// a few percent of full scale, which a motor plays below what a hand feels: a floor and a
// square root keep the order of strengths and make the lightest one felt (Haptics.java).
float felt(float strength) {
    return 0.3f + 0.7f * sqrtf(std::clamp(strength, 0.f, 1.f));
}

class Motor : public igsi::haptics::Sink {
  public:
    // False if the device has no AIDL vibrator HAL.
    bool open() {
        const std::string name = std::string(IVibrator::descriptor) + "/default";
        if (!AServiceManager_isDeclared(name.c_str())) return false;
        mHal = IVibrator::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
        if (!mHal) return false;
        int32_t caps = 0;
        ok(mHal->getCapabilities(&caps), "getCapabilities");
        mAmplitude = caps & IVibrator::CAP_AMPLITUDE_CONTROL;
        mClick = mTick = false;
        if (caps & IVibrator::CAP_COMPOSE_EFFECTS) {
            std::vector<CompositePrimitive> primitives;
            ok(mHal->getSupportedPrimitives(&primitives), "getSupportedPrimitives");
            for (auto p : primitives) {
                mClick |= p == CompositePrimitive::CLICK;
                mTick |= p == CompositePrimitive::LIGHT_TICK;
            }
        }
        mEffects.clear();
        ok(mHal->getSupportedEffects(&mEffects), "getSupportedEffects");
        ALOGI("vibrator: capabilities %#x, amplitude %d, click %d, tick %d, %zu effects", caps,
              mAmplitude, mClick, mTick, mEffects.size());
        return true;
    }

    void tap(float strength, float hz) override {
        const bool sharp = hz >= kSharpHz;
        mUntil = 0;  // a tap takes the motor from a vibration
        if (mClick && mTick) {
            CompositeEffect e;
            e.delayMs = 0;
            e.primitive = sharp && strength < 0.5f ? CompositePrimitive::LIGHT_TICK
                                                   : CompositePrimitive::CLICK;
            e.scale = felt(strength);
            ok(mHal->compose({e}, nullptr), "compose");
            return;
        }
        const Effect effect = strength < 0.45f  ? Effect::TICK
                              : strength < 0.85f ? Effect::CLICK
                                                 : Effect::HEAVY_CLICK;
        const bool has = std::find(mEffects.begin(), mEffects.end(), effect) != mEffects.end();
        if (has) {
            int32_t ms;
            ok(mHal->perform(effect, EffectStrength::STRONG, nullptr, &ms), "perform");
        } else if (mAmplitude) {
            pulse(sharp ? 8 : 12, strength);
        } else {
            pulse(lroundf(8 + 14 * strength), strength);
        }
    }

    void sustain(float strength, float) override {
        const int64_t now = nowMs();
        // What plays already is left running: each pulse starts the motor anew.
        if (mUntil - now > 2 * igsi::haptics::kAgainMs) {
            if (mAmplitude) ok(mHal->setAmplitude(felt(strength)), "setAmplitude");
            return;
        }
        pulse(kLongMs, strength);
        mUntil = now + kLongMs;
    }

    void sustainEnd() override {
        if (mUntil) ok(mHal->off(), "off");
        mUntil = 0;
    }

  private:
    void pulse(int ms, float strength) {
        ok(mHal->on(ms, nullptr), "on");
        if (mAmplitude) ok(mHal->setAmplitude(felt(strength)), "setAmplitude");
    }

    // A HAL that died is found again: init starts us anew.
    void ok(const ndk::ScopedAStatus& status, const char* what) {
        if (status.isOk()) return;
        ALOGW("%s: %s", what, status.getDescription().c_str());
        if (status.getStatus() == STATUS_DEAD_OBJECT) exit(1);
    }

    std::shared_ptr<IVibrator> mHal;
    std::vector<Effect> mEffects;
    bool mAmplitude = false, mClick = false, mTick = false;
    int64_t mUntil = 0;  // when the vibration under way ends by itself; 0: none
};

// As it starts, iOS takes the charger it finds for one plugged in just now, and vibrates for
// it, up to a second after the Home Screen is there: none of that.
bool homeReady() {
    struct stat st;
    if (stat(kHomeReady, &st) != 0) return false;
    const time_t age = time(nullptr) - st.st_mtime;
    return age >= kStartedS || age < 0;  // negative: the clock was set back
}

// One connection's haptics, until it ends.
void play(int fd, Motor* motor) {
    igsi::haptics::Detector detector(kRate, motor);
    uint8_t record[1 << 14];  // an IO cycle is 256 samples, 4096 at most
    bool ready = false;
    for (;;) {
        pollfd p = {fd, POLLIN, 0};
        const int n = poll(&p, 1, detector.active() ? kStoppedMs : -1);
        if (n == 0) {
            detector.end();
            continue;
        }
        if (n < 0) continue;
        const ssize_t got = recv(fd, record, sizeof(record), 0);
        if (got <= 0) break;
        if (!ready && !(ready = homeReady())) continue;  // read and dropped
        detector.feed(record, got);
    }
    detector.end();
}

int listenSocket() {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    strlcpy(addr.sun_path, kSocket, sizeof(addr.sun_path));
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    unlink(kSocket);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(fd, 2) != 0) {
        ALOGE("%s: %s", kSocket, strerror(errno));
        return -1;
    }
    return fd;
}

}  // namespace

int main(int argc, char** argv) {
    Motor motor;
    const bool found = motor.open();
    if (argc == 2 && !strcmp(argv[1], "--test")) {
        if (!found) {
            puts("no AIDL vibrator HAL");
            return 1;
        }
        for (float strength : {0.1f, 0.5f, 1.f}) {
            printf("tap %.1f\n", strength);
            motor.tap(strength, 150);
            usleep(700000);
        }
        puts("vibration, 1 s");
        motor.sustain(0.8f, 150);
        sleep(1);
        motor.sustainEnd();
        puts("done (logcat -s igsi-haptics has the HAL's capabilities and errors)");
        return 0;
    }
    if (!found) {
        ALOGW("no AIDL vibrator HAL: no haptics");
        for (;;) pause();  // not to be started again and again
    }
    const int server = listenSocket();
    if (server < 0) return 1;
    for (;;) {
        const int fd = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) continue;
        ucred peer = {};
        socklen_t len = sizeof(peer);
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == getuid()) {
            play(fd, &motor);
        }
        close(fd);
    }
}
