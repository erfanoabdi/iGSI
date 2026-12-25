// SPDX-License-Identifier: GPL-3.0-or-later
// The interface is no longer in AOSP: ../hidl has it.

#define LOG_TAG "igsi-haptics"

#include "hidl.h"

#include <android/hardware/vibrator/1.2/IVibrator.h>
#include <log/log.h>
#include <stdlib.h>
#include <time.h>

#include "simple.h"

namespace igsi::haptics {

namespace {

using android::sp;
using android::hardware::Return;
namespace V1_0 = android::hardware::vibrator::V1_0;
namespace V1_1 = android::hardware::vibrator::V1_1;
namespace V1_2 = android::hardware::vibrator::V1_2;
using V1_0::EffectStrength;
using V1_0::Status;

class HidlVibrator : public SimpleVibrator {
  public:
    explicit HidlVibrator(sp<V1_0::IVibrator> hal)
        : mHal(std::move(hal)),
          mHal11(V1_1::IVibrator::castFrom(mHal).withDefault(nullptr)),
          mHal12(V1_2::IVibrator::castFrom(mHal).withDefault(nullptr)) {}

    bool hasAmplitude() {
        const Return<bool> r = mHal->supportsAmplitudeControl();
        alive(r, "supportsAmplitudeControl");
        return r.withDefault(false);
    }

    int minor() const { return mHal12 != nullptr ? 2 : mHal11 != nullptr ? 1 : 0; }

    void on(int ms) override { check(mHal->on(ms), "on"); }
    void off() override { check(mHal->off(), "off"); }
    void amplitude(uint8_t level) override { check(mHal->setAmplitude(level), "setAmplitude"); }

    int perform(Tap effect) override {
        int length = 0;
        auto done = [&](Status status, uint32_t ms) {
            // Some say that they play it and not how long.
            if (status == Status::OK) length = ms > 0 && ms < 1000 ? ms : 20;
        };
        const auto strong = EffectStrength::STRONG;
        // Each by the version that brought it.
        switch (effect) {
            case Tap::kClick:
                alive(mHal->perform(V1_0::Effect::CLICK, strong, done), "perform");
                break;
            case Tap::kTick:
                if (mHal11 != nullptr)
                    alive(mHal11->perform_1_1(V1_1::Effect_1_1::TICK, strong, done), "perform_1_1");
                break;
            case Tap::kHeavyClick:
                if (mHal12 != nullptr)
                    alive(mHal12->perform_1_2(V1_2::Effect::HEAVY_CLICK, strong, done),
                          "perform_1_2");
                break;
        }
        return length;
    }

    int64_t now() override {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
    }

  private:
    // A HAL that died is found again: init starts us anew.
    template <class T>
    static bool alive(const Return<T>& r, const char* what) {
        if (r.isOk()) return true;
        ALOGW("%s: %s", what, r.description().c_str());
        if (r.isDeadObject()) exit(1);
        return false;
    }

    static void check(const Return<Status>& r, const char* what) {
        if (!alive(r, what)) return;
        const Status status = r;
        if (status != Status::OK) ALOGW("%s: %s", what, toString(status).c_str());
    }

    const sp<V1_0::IVibrator> mHal;
    const sp<V1_1::IVibrator> mHal11;
    const sp<V1_2::IVibrator> mHal12;
};

struct HidlPlayer : private HidlVibrator, public SimplePlayer {
    explicit HidlPlayer(sp<V1_0::IVibrator> hal)
        : HidlVibrator(std::move(hal)), SimplePlayer(this, hasAmplitude()) {}
    using HidlVibrator::minor;
};

}  // namespace

std::unique_ptr<Sink> openHidl() {
    sp<V1_0::IVibrator> hal = V1_0::IVibrator::getService();
    if (hal == nullptr) return nullptr;
    auto player = std::make_unique<HidlPlayer>(std::move(hal));
    ALOGI("vibrator: HIDL, effects of 1.%d", player->minor());
    return player;
}

}  // namespace igsi::haptics
