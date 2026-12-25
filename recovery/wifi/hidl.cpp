// SPDX-License-Identifier: GPL-3.0-or-later
// The calls and their order are those of the Wi-Fi service's HIDL half (packages/modules/Wifi:
// WifiHalHidlImpl, WifiChipHidlImpl, HalDeviceManager).

#define LOG_TAG "igsi-wifi"

#include "hidl.h"

#include <android/hardware/wifi/1.0/IWifi.h>
#include <android/hardware/wifi/1.6/IWifiChip.h>
#include <log/log.h>
#include <unistd.h>

#include "mode.h"

namespace igsi {

namespace {

using android::sp;
using android::hardware::hidl_string;
using android::hardware::hidl_vec;
using android::hardware::Return;
namespace V1_0 = android::hardware::wifi::V1_0;
namespace V1_6 = android::hardware::wifi::V1_6;
using V1_0::WifiStatus;
using V1_0::WifiStatusCode;

sp<V1_0::IWifi> gWifi;  // held: the HAL is lazy

// Whether the call arrived and the HAL did it.
bool check(const Return<void>& sent, const WifiStatus& status, const char* what) {
    if (!sent.isOk()) {
        ALOGW("%s: %s", what, sent.description().c_str());
        return false;
    }
    if (status.code != WifiStatusCode::SUCCESS) {
        ALOGW("%s: %s %s", what, toString(status.code).c_str(), status.description.c_str());
        return false;
    }
    return true;
}

// The reply of a call that gives a status and one value; the value stays as it was on failure.
template <class T>
auto reply(WifiStatus* status, T* out) {
    return [=](const WifiStatus& s, const auto& value) {
        *status = s;
        if (s.code == WifiStatusCode::SUCCESS) *out = value;
    };
}

void start() {
    // It may still be stopping from an earlier run.
    for (int i = 0; i < 4; i++) {
        WifiStatus status{WifiStatusCode::ERROR_UNKNOWN, ""};
        const auto sent = gWifi->start([&](const WifiStatus& s) { status = s; });
        if (check(sent, status, "IWifi.start") ||
            status.code != WifiStatusCode::ERROR_NOT_AVAILABLE) {
            return;
        }
        usleep(20000);
    }
}

void configure(const sp<V1_0::IWifiChip>& chip) {
    WifiStatus status{WifiStatusCode::ERROR_UNKNOWN, ""};
    V1_0::ChipModeId id = 0;
    bool found = false;
    // 1.6 has modes of its own type.
    const sp<V1_6::IWifiChip> chip16 = V1_6::IWifiChip::castFrom(chip).withDefault(nullptr);
    if (chip16 != nullptr) {
        hidl_vec<V1_6::IWifiChip::ChipMode> modes;
        check(chip16->getAvailableModes_1_6(reply(&status, &modes)), status,
              "getAvailableModes_1_6");
        if (const auto* mode = stationMode(modes, V1_6::IfaceConcurrencyType::STA)) {
            id = mode->id;
            found = true;
        }
    } else {
        hidl_vec<V1_0::IWifiChip::ChipMode> modes;
        check(chip->getAvailableModes(reply(&status, &modes)), status, "getAvailableModes");
        if (const auto* mode = stationMode(modes, V1_0::IfaceType::STA)) {
            id = mode->id;
            found = true;
        }
    }
    if (!found) return;
    status = {WifiStatusCode::ERROR_UNKNOWN, ""};
    const auto sent = chip->configureChip(id, [&](const WifiStatus& s) { status = s; });
    check(sent, status, "configureChip");
}

}  // namespace

bool startHidlWifi(std::string* name) {
    gWifi = V1_0::IWifi::getService();
    if (gWifi == nullptr) return false;
    start();
    WifiStatus status{WifiStatusCode::ERROR_UNKNOWN, ""};
    hidl_vec<V1_0::ChipId> chips;
    if (!check(gWifi->getChipIds(reply(&status, &chips)), status, "getChipIds") ||
        chips.size() == 0) {
        return true;
    }
    sp<V1_0::IWifiChip> chip;
    if (!check(gWifi->getChip(chips[0], reply(&status, &chip)), status, "getChip") ||
        chip == nullptr) {
        return true;
    }
    hidl_vec<hidl_string> names;
    if (check(chip->getStaIfaceNames(reply(&status, &names)), status, "getStaIfaceNames") &&
        names.size() != 0) {
        *name = names[0];
        return true;
    }
    configure(chip);
    sp<V1_0::IWifiStaIface> iface;
    if (!check(chip->createStaIface(reply(&status, &iface)), status, "createStaIface") ||
        iface == nullptr) {
        return true;
    }
    hidl_string made;
    if (check(iface->getName(reply(&status, &made)), status, "getName")) *name = made;
    return true;
}

}  // namespace igsi
