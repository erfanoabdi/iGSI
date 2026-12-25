// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-audio-services: what audioserver needs from system_server, which this image does not
// have. audioserver registers media.audio_flinger only once "activity" and "sensor_privacy"
// answer, and lets an app open a stream only once system_server has told it that app's
// package and permissions. This stands in for both: nothing is restricted, and only iDroid's
// user (2900) is made known. Runs as system, which audioserver demands for that push.
//
// It is also AudioService for calls and Bluetooth headsets (call.h): the audio mode, the
// headset's devices, the call's volume and the microphone's mute. And it is who tells audio
// policy of headphones in the jack or on USB (wired.h).
//
// Cameras and codecs need two more: "processinfo", without which no camera opens, and
// "media.camera.proxy", without which cameraserver takes the camera for disabled by policy.

#define LOG_TAG "igsi-audio-services"

#include <android-base/properties.h>
#include <android/media/IAudioPolicyService.h>
#include <android/os/BnProcessInfoService.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <com/android/media/permission/INativePermissionController.h>
#include <log/log.h>
#include <private/android_filesystem_config.h>
#include <sched.h>
#include <string.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <vector>

#include "call_policy.h"

using namespace android;
namespace calls = igsi::audio;
using android::media::audio::common::AudioDeviceDescription;
using android::media::audio::common::AudioDeviceType;
using android::media::audio::common::AudioStreamType;
using com::android::media::permission::INativePermissionController;
using com::android::media::permission::PermissionEnum;
using com::android::media::permission::UidPackageState;

namespace {

constexpr int kAppUid = 2900;  // iDroid's user (rootdir/init.igsi.rc)

// Answers every call with "no exception" and zeros: success, no, none, allowed, granted
// (PERMISSION_GRANTED and MODE_ALLOWED are both 0). `yes` is the one call that must say 1.
class Stub : public BBinder {
  public:
    Stub(const char* descriptor, uint32_t yes) : mDescriptor(descriptor), mYes(yes) {}

    const String16& getInterfaceDescriptor() const override { return mDescriptor; }

  protected:
    status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply,
                        uint32_t flags) override {
        if (code < FIRST_CALL_TRANSACTION || code > LAST_CALL_TRANSACTION) {
            return BBinder::onTransact(code, data, reply, flags);
        }
        if (reply != nullptr) {
            reply->writeInt32(0);
            reply->writeInt32(code == mYes ? 1 : 0);
            for (int i = 0; i < 6; i++) reply->writeInt32(0);
        }
        return OK;
    }

  private:
    const String16 mDescriptor;
    const uint32_t mYes;
};

// ISchedulingPolicyService (frameworks/av/media/utils): requestPriority, the first call, is
// system_server's to carry out; requestCpusetBoost, the second, is only acknowledged.
class SchedulingPolicy : public BBinder {
  public:
    const String16& getInterfaceDescriptor() const override { return mDescriptor; }

  protected:
    status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply,
                        uint32_t flags) override {
        if (code < FIRST_CALL_TRANSACTION || code > LAST_CALL_TRANSACTION) {
            return BBinder::onTransact(code, data, reply, flags);
        }
        int32_t result = 0;
        if (code == FIRST_CALL_TRANSACTION) {
            if (!data.enforceInterface(mDescriptor)) return PERMISSION_DENIED;
            data.readInt32();  // pid
            const int32_t tid = data.readInt32();
            const int32_t prio = data.readInt32();
            const uid_t caller = IPCThreadState::self()->getCallingUid();
            // Android's limits for what audio asks: audioserver, and SCHED_FIFO 1 to 3.
            sched_param param = {.sched_priority = prio};
            if ((caller != AID_AUDIOSERVER && caller != AID_ROOT) || prio < 1 || prio > 3) {
                result = PERMISSION_DENIED;
            } else if (sched_setscheduler(tid, SCHED_FIFO | SCHED_RESET_ON_FORK, &param) != 0) {
                result = -errno;
                ALOGW("priority %d for thread %d: %s", prio, tid, strerror(errno));
            } else {
                ALOGD("priority %d for thread %d", prio, tid);
            }
        }
        if (reply != nullptr) {
            reply->writeInt32(0);
            reply->writeInt32(result);
        }
        return OK;
    }

  private:
    const String16 mDescriptor{"android.os.ISchedulingPolicyService"};
};

// package_native: audioserver asks it for a uid's name (for its metrics and dumpsys), and
// waits seconds for it each time it is missing. getNamesForUids is its first call.
class PackageNative : public Stub {
  public:
    PackageNative() : Stub("android.content.pm.IPackageManagerNative", 0) {}

  protected:
    status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply,
                        uint32_t flags) override {
        if (code != FIRST_CALL_TRANSACTION || reply == nullptr) {
            return Stub::onTransact(code, data, reply, flags);
        }
        reply->writeInt32(0);
        reply->writeInt32(1);  // one name
        reply->writeString16(String16("igsi"));
        return OK;
    }
};

// Whoever uses a camera or a codec is in front: there is nothing else to yield to.
class ProcessInfo : public os::BnProcessInfoService {
    static constexpr int kStateTop = 2;  // ActivityManager.PROCESS_STATE_TOP

    binder::Status getProcessStatesFromPids(const std::vector<int32_t>& pids,
                                            std::vector<int32_t>* states) override {
        states->assign(pids.size(), kStateTop);
        return binder::Status::ok();
    }

    binder::Status getProcessStatesAndOomScoresFromPids(const std::vector<int32_t>& pids,
                                                        std::vector<int32_t>* states,
                                                        std::vector<int32_t>* scores) override {
        states->assign(pids.size(), kStateTop);
        scores->assign(pids.size(), 0);
        return binder::Status::ok();
    }
};

struct Service {
    const char* name;
    const char* descriptor;
    uint32_t yes;
};

// IPermissionController's first call is checkPermission, which answers a boolean.
constexpr Service kServices[] = {
        {"activity", "android.app.IActivityManager", 0},
        {"sensor_privacy", "android.hardware.ISensorPrivacyManager", 0},
        {"permission", "android.os.IPermissionController", IBinder::FIRST_CALL_TRANSACTION},
        {"permission_checker", "android.permission.IPermissionChecker", 0},
        {"appops", "com.android.internal.app.IAppOpsService", 0},
        // sensorservice waits five seconds for it at each sensor it turns on or off.
        {"batterystats", "com.android.internal.app.IBatteryStats", 0},
        // Not disabled, no rotation, no autoframing.
        {"media.camera.proxy", "android.hardware.ICameraServiceProxy", 0},
};

void add(const sp<IServiceManager>& sm, const char* name, const sp<IBinder>& binder) {
    // A real one is left alone.
    if (sm->checkService(String16(name)) != nullptr) {
        ALOGW("%s already exists", name);
        return;
    }
    const status_t err = sm->addService(String16(name), binder);
    if (err != OK) ALOGE("addService %s: %d", name, err);
}

bool populate(const sp<IBinder>& binder) {
    auto policy = interface_cast<media::IAudioPolicyService>(binder);
    sp<INativePermissionController> controller;
    auto status = policy->getPermissionController(&controller);
    if (!status.isOk() || controller == nullptr) {
        ALOGE("getPermissionController: %s", status.toString8().c_str());
        return false;
    }

    UidPackageState::PackageState package;
    package.packageName = "dev.igsi.audio";
    package.targetSdk = __ANDROID_API_FUTURE__;
    package.isPlaybackCaptureAllowed = false;
    package.pccId = -1;
    UidPackageState state;
    state.uid = kAppUid;
    state.packageStates = {package};
    status = controller->populatePackagesForUids({state});
    if (!status.isOk()) ALOGE("populatePackagesForUids: %s", status.toString8().c_str());

    // An empty list counts as "never told", so what 2900 does not get names root alone.
    for (int i = 0; i < static_cast<int>(PermissionEnum::ENUM_SIZE); i++) {
        const auto perm = static_cast<PermissionEnum>(i);
        const bool granted = perm == PermissionEnum::RECORD_AUDIO ||
                             perm == PermissionEnum::MODIFY_AUDIO_SETTINGS;
        status = controller->populatePermissionState(perm,
                                                     {granted ? kAppUid : static_cast<int>(AID_ROOT)});
        if (!status.isOk()) ALOGE("populatePermissionState: %s", status.toString8().c_str());
    }

    // AudioService would set the stream volumes. Full level here: iOS's volume is applied to
    // the samples by igsi-audio.
    constexpr int kMax = 15;
    AudioDeviceDescription device;
    device.type = AudioDeviceType::OUT_DEFAULT;
    for (int s = static_cast<int>(AudioStreamType::VOICE_CALL);
         s <= static_cast<int>(AudioStreamType::TTS); s++) {
        const auto stream = static_cast<AudioStreamType>(s);
        status = policy->initStreamVolume(stream, 0, kMax);
        if (status.isOk()) status = policy->setStreamVolumeIndex(stream, device, kMax, false);
        if (!status.isOk()) ALOGW("stream %d volume: %s", s, status.toString8().c_str());
    }
    ALOGI("audioserver told about uid %d", kAppUid);
    return true;
}

}  // namespace

int main() {
    ProcessState::self()->startThreadPool();
    sp<IServiceManager> sm = defaultServiceManager();
    for (const Service& service : kServices) {
        add(sm, service.name, sp<Stub>::make(service.descriptor, service.yes));
    }
    add(sm, "scheduling_policy", sp<SchedulingPolicy>::make());
    add(sm, "package_native", sp<PackageNative>::make());
    add(sm, "processinfo", sp<ProcessInfo>::make());

    // Again each time audioserver restarts.
    sp<IBinder> told;
    calls::CallAudio call;
    calls::watchWired();
    uint32_t serial = 0;
    for (;;) {
        sp<IBinder> policy = sm->checkService(String16("media.audio_policy"));
        if (policy != nullptr && policy != told && populate(policy)) {
            told = policy;
            call.reset();
        }
        if (policy != nullptr && policy == told) {
            calls::State state;
            state.call = base::GetProperty(calls::kCallProperty, "") == "1";
            state.sco = calls::parseSco(base::GetProperty(calls::kScoProperty, ""));
            state.volume = calls::parseVolume(base::GetProperty(calls::kVolumeProperty, ""));
            state.muted = base::GetProperty(calls::kMuteProperty, "") == "1";
            state.callVolume =
                    calls::parseCallVolume(base::GetProperty(calls::kCallVolumeProperty, ""));
            state.speaker = base::GetProperty(calls::kSpeakerProperty, "") == "1";
            state.wired = calls::parseWired(base::GetProperty(calls::kWiredProperty, ""));
            call.apply(state, calls::audioserverPolicy());
        }
        // Until a property changes, or a second to look for a new audioserver.
        const timespec second = {1, 0};
        __system_property_wait(nullptr, serial, &serial, &second);
    }
}
