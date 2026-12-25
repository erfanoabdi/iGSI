// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

#include "detector.h"

namespace igsi::haptics {

// The HIDL vibrator HAL (1.0 to 1.3); null if the vendor has none.
std::unique_ptr<Sink> openHidl();

}  // namespace igsi::haptics
