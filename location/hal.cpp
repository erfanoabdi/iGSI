// SPDX-License-Identifier: GPL-3.0-or-later
// The calls and their order are frameworks/base's GnssNative (services/core/jni/gnss).

#define LOG_TAG "igsi-location"

#include "hal.h"

#include <aidl/android/hardware/gnss/BnGnssCallback.h>
#include <aidl/android/hardware/gnss/IGnss.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <hwbinder/ProcessState.h>
#include <android/hardware/gnss/2.1/IGnss.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>
#include <time.h>
#include <unistd.h>

#include <string>

namespace igsi::location {

int64_t boottimeNs() {
    timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

namespace {

constexpr int kIntervalMs = 1000;

namespace aidlg = aidl::android::hardware::gnss;

class AidlCallback : public aidlg::BnGnssCallback {
  public:
    explicit AidlCallback(Listener* l) : mListener(l) {}

    ndk::ScopedAStatus gnssSetCapabilitiesCb(int32_t capabilities) override {
        ALOGI("capabilities %#x", capabilities);
        return ok();
    }
    ndk::ScopedAStatus gnssStatusCb(GnssStatusValue) override { return ok(); }
    ndk::ScopedAStatus gnssSvStatusCb(const std::vector<GnssSvInfo>&) override { return ok(); }
    ndk::ScopedAStatus gnssLocationCb(const aidlg::GnssLocation& l) override {
        using L = aidlg::GnssLocation;
        const int flags = l.gnssLocationFlags;
        Fix f;
        if (flags & L::HAS_LAT_LONG) {
            f.latitude = l.latitudeDegrees;
            f.longitude = l.longitudeDegrees;
        }
        if (flags & L::HAS_ALTITUDE) f.altitude = l.altitudeMeters;
        if (flags & L::HAS_HORIZONTAL_ACCURACY) f.horizontalAccuracy = l.horizontalAccuracyMeters;
        if (flags & L::HAS_VERTICAL_ACCURACY) f.verticalAccuracy = l.verticalAccuracyMeters;
        if (flags & L::HAS_SPEED) f.speed = l.speedMetersPerSec;
        if (flags & L::HAS_BEARING) f.course = l.bearingDegrees;
        f.boottimeNs = l.elapsedRealtime.flags & aidlg::ElapsedRealtime::HAS_TIMESTAMP_NS
                               ? l.elapsedRealtime.timestampNs
                               : boottimeNs();
        mListener->onFix(f);
        return ok();
    }
    ndk::ScopedAStatus gnssNmeaCb(int64_t, const std::string&) override { return ok(); }
    // The HAL's wake locks: we run it only while the screen is on, when the phone is awake.
    ndk::ScopedAStatus gnssAcquireWakelockCb() override { return ok(); }
    ndk::ScopedAStatus gnssReleaseWakelockCb() override { return ok(); }
    ndk::ScopedAStatus gnssSetSystemInfoCb(const GnssSystemInfo&) override { return ok(); }
    ndk::ScopedAStatus gnssRequestTimeCb() override {
        mListener->onTimeRequest();
        return ok();
    }
    // There is no network location here.
    ndk::ScopedAStatus gnssRequestLocationCb(bool, bool) override { return ok(); }
    ndk::ScopedAStatus gnssSetSignalTypeCapabilitiesCb(
            const std::vector<aidlg::GnssSignalType>&) override {
        return ok();
    }

  private:
    static ndk::ScopedAStatus ok() { return ndk::ScopedAStatus::ok(); }
    Listener* const mListener;
};

class AidlGnss : public Gnss {
  public:
    explicit AidlGnss(std::shared_ptr<aidlg::IGnss> hal) : mHal(std::move(hal)) {}

    bool init(Listener* l) {
        mCallback = ndk::SharedRefBase::make<AidlCallback>(l);
        mDeath = AIBinder_DeathRecipient_new([](void*) {
            ALOGE("the GNSS HAL died");
            _exit(1);
        });
        AIBinder_linkToDeath(mHal->asBinder().get(), mDeath, this);
        return check(mHal->setCallback(mCallback), "setCallback");
    }

    bool start() override {
        aidlg::IGnss::PositionModeOptions options;
        // Without SUPL (the carrier's assistance server) only the receiver itself.
        options.mode = aidlg::IGnss::GnssPositionMode::STANDALONE;
        options.recurrence = aidlg::IGnss::GnssPositionRecurrence::RECURRENCE_PERIODIC;
        options.minIntervalMs = kIntervalMs;
        check(mHal->setPositionMode(options), "setPositionMode");
        return check(mHal->start(), "start");
    }

    void stop() override { check(mHal->stop(), "stop"); }

    void injectTime(int64_t utcMs, int64_t elapsedMs, int uncertaintyMs) override {
        check(mHal->injectTime(utcMs, elapsedMs, uncertaintyMs), "injectTime");
    }

  private:
    static bool check(const ndk::ScopedAStatus& s, const char* what) {
        if (!s.isOk()) ALOGW("%s: %s", what, s.getDescription().c_str());
        return s.isOk();
    }

    std::shared_ptr<aidlg::IGnss> mHal;
    std::shared_ptr<AidlCallback> mCallback;
    AIBinder_DeathRecipient* mDeath = nullptr;
};

using android::sp;
using android::hardware::hidl_string;
using android::hardware::hidl_vec;
using android::hardware::Return;
using android::hardware::Void;
namespace V1_0 = android::hardware::gnss::V1_0;
namespace V1_1 = android::hardware::gnss::V1_1;
namespace V2_0 = android::hardware::gnss::V2_0;
namespace V2_1 = android::hardware::gnss::V2_1;

// One callback for every version: each extends the one before.
class HidlCallback : public V2_1::IGnssCallback {
  public:
    explicit HidlCallback(Listener* l) : mListener(l) {}

    Return<void> gnssLocationCb(const V1_0::GnssLocation& l) override {
        deliver(l, boottimeNs());
        return Void();
    }
    Return<void> gnssLocationCb_2_0(const V2_0::GnssLocation& l) override {
        const bool timed = static_cast<uint16_t>(l.elapsedRealtime.flags) &
                           static_cast<uint16_t>(V2_0::ElapsedRealtimeFlags::HAS_TIMESTAMP_NS);
        deliver(l.v1_0, timed ? static_cast<int64_t>(l.elapsedRealtime.timestampNs) : boottimeNs());
        return Void();
    }
    Return<void> gnssRequestTimeCb() override {
        mListener->onTimeRequest();
        return Void();
    }

    Return<void> gnssStatusCb(V1_0::IGnssCallback::GnssStatusValue) override { return Void(); }
    Return<void> gnssSvStatusCb(const V1_0::IGnssCallback::GnssSvStatus&) override { return Void(); }
    Return<void> gnssSvStatusCb_2_0(const hidl_vec<V2_0::IGnssCallback::GnssSvInfo>&) override {
        return Void();
    }
    Return<void> gnssSvStatusCb_2_1(const hidl_vec<V2_1::IGnssCallback::GnssSvInfo>&) override {
        return Void();
    }
    Return<void> gnssNmeaCb(int64_t, const hidl_string&) override { return Void(); }
    Return<void> gnssSetCapabilitesCb(uint32_t) override { return Void(); }
    Return<void> gnssSetCapabilitiesCb_2_0(uint32_t) override { return Void(); }
    Return<void> gnssSetCapabilitiesCb_2_1(uint32_t) override { return Void(); }
    Return<void> gnssAcquireWakelockCb() override { return Void(); }
    Return<void> gnssReleaseWakelockCb() override { return Void(); }
    Return<void> gnssSetSystemInfoCb(const V1_0::IGnssCallback::GnssSystemInfo&) override {
        return Void();
    }
    Return<void> gnssNameCb(const hidl_string&) override { return Void(); }
    Return<void> gnssRequestLocationCb(bool) override { return Void(); }
    Return<void> gnssRequestLocationCb_2_0(bool, bool) override { return Void(); }

  private:
    void deliver(const V1_0::GnssLocation& l, int64_t boottime) {
        const uint16_t flags = l.gnssLocationFlags;
        auto has = [flags](V1_0::GnssLocationFlags f) { return flags & static_cast<uint16_t>(f); };
        Fix f;
        if (has(V1_0::GnssLocationFlags::HAS_LAT_LONG)) {
            f.latitude = l.latitudeDegrees;
            f.longitude = l.longitudeDegrees;
        }
        if (has(V1_0::GnssLocationFlags::HAS_ALTITUDE)) f.altitude = l.altitudeMeters;
        if (has(V1_0::GnssLocationFlags::HAS_HORIZONTAL_ACCURACY))
            f.horizontalAccuracy = l.horizontalAccuracyMeters;
        if (has(V1_0::GnssLocationFlags::HAS_VERTICAL_ACCURACY))
            f.verticalAccuracy = l.verticalAccuracyMeters;
        if (has(V1_0::GnssLocationFlags::HAS_SPEED)) f.speed = l.speedMetersPerSec;
        if (has(V1_0::GnssLocationFlags::HAS_BEARING)) f.course = l.bearingDegrees;
        f.boottimeNs = boottime;
        mListener->onFix(f);
    }

    Listener* const mListener;
};

struct Died : android::hardware::hidl_death_recipient {
    void serviceDied(uint64_t, const android::wp<android::hidl::base::V1_0::IBase>&) override {
        ALOGE("the GNSS HAL died");
        _exit(1);
    }
};

class HidlGnss : public Gnss {
  public:
    explicit HidlGnss(sp<V1_0::IGnss> hal) : mHal(std::move(hal)) {}

    bool init(Listener* l) {
        mCallback = new HidlCallback(l);
        mDeath = new Died();
        mHal->linkToDeath(mDeath, 0).isOk();
        // The newest the HAL has: it then delivers that version's callbacks.
        sp<V2_1::IGnss> v21 = V2_1::IGnss::castFrom(mHal).withDefault(nullptr);
        if (v21 != nullptr) return check(v21->setCallback_2_1(mCallback), "setCallback_2_1");
        sp<V2_0::IGnss> v20 = V2_0::IGnss::castFrom(mHal).withDefault(nullptr);
        if (v20 != nullptr) return check(v20->setCallback_2_0(mCallback), "setCallback_2_0");
        sp<V1_1::IGnss> v11 = V1_1::IGnss::castFrom(mHal).withDefault(nullptr);
        if (v11 != nullptr) return check(v11->setCallback_1_1(mCallback), "setCallback_1_1");
        return check(mHal->setCallback(mCallback), "setCallback");
    }

    bool start() override {
        check(mHal->setPositionMode(V1_0::IGnss::GnssPositionMode::STANDALONE,
                                    V1_0::IGnss::GnssPositionRecurrence::RECURRENCE_PERIODIC,
                                    kIntervalMs, 0, 0),
              "setPositionMode");
        return check(mHal->start(), "start");
    }

    void stop() override { check(mHal->stop(), "stop"); }

    void injectTime(int64_t utcMs, int64_t elapsedMs, int uncertaintyMs) override {
        check(mHal->injectTime(utcMs, elapsedMs, uncertaintyMs), "injectTime");
    }

  private:
    static bool check(const Return<bool>& r, const char* what) {
        const bool ok = r.isOk() && static_cast<bool>(r);
        if (!ok) ALOGW("%s failed", what);
        return ok;
    }

    sp<V1_0::IGnss> mHal;
    sp<HidlCallback> mCallback;
    sp<Died> mDeath;
};

}  // namespace

std::unique_ptr<Gnss> openGnss(Listener* listener) {
    const std::string name = std::string(aidlg::IGnss::descriptor) + "/default";
    if (AServiceManager_isDeclared(name.c_str())) {
        auto hal = aidlg::IGnss::fromBinder(
                ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
        if (hal) {
            ABinderProcess_setThreadPoolMaxThreadCount(1);
            ABinderProcess_startThreadPool();
            auto gnss = std::make_unique<AidlGnss>(std::move(hal));
            if (!gnss->init(listener)) return nullptr;
            ALOGI("GNSS HAL: AIDL");
            return gnss;
        }
    }
    sp<V1_0::IGnss> hal = V1_0::IGnss::getService();
    if (hal == nullptr) return nullptr;
    android::hardware::configureRpcThreadpool(1, false /* callerWillJoin */);
    android::hardware::ProcessState::self()->startThreadPool();  // or no callback arrives
    auto gnss = std::make_unique<HidlGnss>(std::move(hal));
    if (!gnss->init(listener)) return nullptr;
    ALOGI("GNSS HAL: HIDL");
    return gnss;
}

}  // namespace igsi::location
