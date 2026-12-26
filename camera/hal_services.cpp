// SPDX-License-Identifier: GPL-3.0-or-later
// What camera HALs want of system_server: a Pixel's waits for both of these, without a limit,
// before it says which cameras there are.
#define LOG_TAG "igsi-camera-services"

#include <aidl/android/frameworks/stats/BnStats.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <jni.h>
#include <log/log.h>
#include <sensorserviceaidl/SensorManagerAidl.h>

#include <memory>
#include <string>

using aidl::android::frameworks::stats::BnStats;
using aidl::android::frameworks::stats::VendorAtom;
using android::frameworks::sensorservice::implementation::SensorManagerAidl;

namespace {

// Nobody reads the statistics.
class Stats : public BnStats {
    ndk::ScopedAStatus reportVendorAtom(const VendorAtom&) override {
        return ndk::ScopedAStatus::ok();
    }
};

// SensorManagerAidl delivers events only with a Java VM, which it does no more with than attach
// its thread. There is none here.
jint attach(JavaVM*, JNIEnv** env, void*) {
    *env = nullptr;
    return JNI_OK;
}
jint detach(JavaVM*) { return JNI_OK; }

const JNIInvokeInterface kNoVm = {
        .AttachCurrentThread = attach,
        .DetachCurrentThread = detach,
};

void add(const std::shared_ptr<ndk::ICInterface>& service, const char* descriptor) {
    const std::string name = std::string(descriptor) + "/default";
    const auto err = AServiceManager_addService(service->asBinder().get(), name.c_str());
    if (err != EX_NONE) ALOGE("addService %s: %d", name.c_str(), err);
}

}  // namespace

int main() {
    static JavaVM vm{&kNoVm};
    ABinderProcess_startThreadPool();
    add(ndk::SharedRefBase::make<Stats>(), Stats::descriptor);
    add(ndk::SharedRefBase::make<SensorManagerAidl>(&vm), SensorManagerAidl::descriptor);
    ABinderProcess_joinThreadPool();
}
