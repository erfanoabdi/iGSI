// SPDX-License-Identifier: GPL-3.0-or-later
#include "services.h"

#include <android/hardware/ICameraService.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>

namespace igsi {
void start_binder() {
    android::ProcessState::self()->startThreadPool();
}

void allow_user() {
    const auto binder = android::defaultServiceManager()->checkService(
            android::String16("media.camera"));
    if (binder == nullptr) return;
    auto camera = android::interface_cast<android::hardware::ICameraService>(binder);
    camera->notifySystemEvent(android::hardware::ICameraService::EVENT_USER_SWITCHED, {0});
}

}  // namespace igsi
