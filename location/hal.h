// SPDX-License-Identifier: GPL-3.0-or-later
// The GNSS HAL, as LocationManagerService drives it: AIDL, else HIDL 2.0 or 2.1.
#pragma once

#include <stdint.h>

#include <memory>

#include "logic.h"

namespace igsi::location {

// What the HAL calls back with, on its own threads.
class Listener {
  public:
    virtual void onFix(const Fix& fix) = 0;
    virtual void onTimeRequest() = 0;

  protected:
    ~Listener() = default;
};

class Gnss {
  public:
    virtual ~Gnss() = default;
    // One fix a second until stop().
    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual void injectTime(int64_t utcMs, int64_t elapsedMs, int uncertaintyMs) = 0;
};

// Null if the device has no GNSS HAL. Ends the process if the HAL dies later (init starts us
// again).
std::unique_ptr<Gnss> openGnss(Listener* listener);

int64_t boottimeNs();

}  // namespace igsi::location
