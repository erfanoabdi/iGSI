// SPDX-License-Identifier: GPL-3.0-or-later
// A watch that charges shows Nightstand mode when left alone, and a phone is often on a cable:
// iDroid's app tells its watch that it runs on its battery (BatteryLink.java).
#pragma once

#include <stdlib.h>

#include "idroid/kernel/battery.h"

namespace igsi {

inline void onItsBattery(idroid::battery::Report* r) {
    r->status = 3;  // BatteryManager.BATTERY_STATUS_DISCHARGING
    r->plugged = 0;
    r->current = -abs(r->current);
}

}  // namespace igsi
