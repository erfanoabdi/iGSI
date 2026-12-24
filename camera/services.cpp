// SPDX-License-Identifier: GPL-3.0-or-later
#define LOG_TAG "igsi-camera"

#include "services.h"

#include <android/hardware/ICameraService.h>
#include <android/os/BnProcessInfoService.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>
#include <log/log.h>

#include <vector>

namespace igsi {
namespace {

// The camera is the only client there is: it is in front, with nothing to yield to.
class ProcessInfo : public android::os::BnProcessInfoService {
    static constexpr int kStateTop = 2;  // ActivityManager.PROCESS_STATE_TOP

    android::binder::Status getProcessStatesFromPids(const std::vector<int32_t>& pids,
                                                     std::vector<int32_t>* states) override {
        states->assign(pids.size(), kStateTop);
        return android::binder::Status::ok();
    }

    android::binder::Status getProcessStatesAndOomScoresFromPids(
            const std::vector<int32_t>& pids, std::vector<int32_t>* states,
            std::vector<int32_t>* scores) override {
        states->assign(pids.size(), kStateTop);
        scores->assign(pids.size(), 0);
        return android::binder::Status::ok();
    }
};

}  // namespace

void start_binder() {
    android::ProcessState::self()->startThreadPool();
}

void add_process_info() {
    const auto sm = android::defaultServiceManager();
    const android::String16 name("processinfo");
    if (sm->checkService(name) != nullptr) return;
    const auto status = sm->addService(name, android::sp<ProcessInfo>::make());
    if (status != android::OK) ALOGE("addService processinfo: %d", status);
}

void allow_user() {
    const auto binder = android::defaultServiceManager()->checkService(
            android::String16("media.camera"));
    if (binder == nullptr) return;
    auto camera = android::interface_cast<android::hardware::ICameraService>(binder);
    camera->notifySystemEvent(android::hardware::ICameraService::EVENT_USER_SWITCHED, {0});
}

}  // namespace igsi
