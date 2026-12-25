// SPDX-License-Identifier: GPL-3.0-or-later
// The panel's power mode, and iOS's Always-On display as Android has one: the panel draws in
// DOZE, and once the picture has stood still it keeps it by itself and the CPU may suspend
// (../sleep/). Only on a panel whose vendor says so (panelsupport.h).
#pragma once

#include <stdint.h>

#include "panelsupport.h"

namespace igsi {

// android::hardware::graphics::composer's PowerMode. SurfaceFlinger makes the two of DOZE ON
// where the panel has none, without telling.
enum PanelMode { kPanelOff = 0, kPanelDoze = 1, kPanelOn = 2, kPanelDozeSuspend = 3 };

// What the panel is left to do. Resting: it keeps the picture and the CPU may suspend.
enum PanelState { kStateOff, kStateOn, kStateDrawing, kStateResting };

// How long after the last picture or brightness the panel is left to keep it.
constexpr int64_t kPanelQuietMs = 1000;

// `quietMs`: since the last thing that changed what the panel shows. Without `support.suspend`
// an Always-On display is drawn all the time.
inline PanelState panelState(PanelSupport support, bool powered, bool alwaysOn, int64_t quietMs) {
    if (!powered) return kStateOff;
    if (!alwaysOn) return kStateOn;
    return !support.suspend || quietMs < kPanelQuietMs ? kStateDrawing : kStateResting;
}

inline PanelMode panelMode(PanelSupport support, PanelState state) {
    switch (state) {
        case kStateOff: return kPanelOff;
        case kStateOn: return kPanelOn;
        case kStateDrawing: return kPanelDoze;
        case kStateResting: return support.dozeSuspend ? kPanelDozeSuspend : kPanelDoze;
    }
    return kPanelOn;
}

}  // namespace igsi
