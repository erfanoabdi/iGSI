// SPDX-License-Identifier: GPL-3.0-or-later
// As Android's LightsService does it. Its HIDL interface is no longer in AOSP: ../hidl has it.

#define LOG_TAG "igsi-display"

#include "backlight.h"

#include <aidl/android/hardware/light/ILights.h>
#include <android/binder_manager.h>
#include <android/hardware/light/2.0/ILight.h>
#include <log/log.h>

#include <string>
#include <vector>

namespace igsi {

namespace {

namespace aidll = aidl::android::hardware::light;
namespace hidll = android::hardware::light::V2_0;

bool setAidl(const std::string& name, uint32_t color) {
    // Found anew each time, and not waited for: the screen's thread is not to hang on it.
    const auto hal = aidll::ILights::fromBinder(
            ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
    std::vector<aidll::HwLight> lights;
    if (!hal || !hal->getLights(&lights).isOk()) return false;
    const aidll::HwLight* backlight = nullptr;
    for (const auto& light : lights) {
        if (light.type == aidll::LightType::BACKLIGHT &&
            (!backlight || light.ordinal < backlight->ordinal)) {
            backlight = &light;
        }
    }
    if (!backlight) return false;
    aidll::HwLightState state;
    state.color = static_cast<int32_t>(color);
    state.flashMode = aidll::FlashMode::NONE;
    state.brightnessMode = aidll::BrightnessMode::USER;
    const auto status = hal->setLightState(backlight->id, state);
    if (!status.isOk()) ALOGW("setLightState: %s", status.getDescription().c_str());
    return status.isOk();
}

bool setHidl(uint32_t color) {
    const auto hal = hidll::ILight::tryGetService();
    if (hal == nullptr) return false;
    const auto status = hal->setLight(hidll::Type::BACKLIGHT,
                                      {color, hidll::Flash::NONE, 0, 0, hidll::Brightness::USER})
                                .withDefault(hidll::Status::UNKNOWN);
    if (status != hidll::Status::SUCCESS) ALOGW("setLight: %s", toString(status).c_str());
    return status == hidll::Status::SUCCESS;
}

}  // namespace

bool setBacklight(float level, bool on) {
    const uint32_t color = backlightColor(level, on);
    static const std::string name = std::string(aidll::ILights::descriptor) + "/default";
    return AServiceManager_isDeclared(name.c_str()) ? setAidl(name, color) : setHidl(color);
}

}  // namespace igsi
