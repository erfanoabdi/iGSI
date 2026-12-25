// SPDX-License-Identifier: GPL-3.0-or-later
// Which of a Wi-Fi chip's modes to take, for the HAL's AIDL and HIDL types alike.
#pragma once

namespace igsi {

// The first mode in which there can be a station; null: none.
template <class Modes, class Type>
auto stationMode(const Modes& modes, Type station) -> decltype(&*modes.begin()) {
    for (const auto& mode : modes) {
        for (const auto& combination : mode.availableCombinations) {
            for (const auto& limit : combination.limits) {
                for (auto type : limit.types) {
                    if (type == station) return &mode;
                }
            }
        }
    }
    return nullptr;
}

}  // namespace igsi
