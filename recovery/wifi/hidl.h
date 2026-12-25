// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace igsi {

// Loads the driver and makes the station interface through a HIDL Wi-Fi HAL (1.0 to 1.6), which
// stays held. False if the vendor has none. The interface's name, if the HAL gave one, in *iface.
bool startHidlWifi(std::string* iface);

}  // namespace igsi
