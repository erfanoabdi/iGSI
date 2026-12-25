// SPDX-License-Identifier: GPL-3.0-or-later
// Whether the panel has Android's DOZE, and the CPU may suspend under it. SurfaceFlinger makes
// DOZE ON on a panel without it and tells no client (nor does its dump), and the composer takes
// one client only, which is SurfaceFlinger. What stock Android goes by is the vendor's overlays,
// which lie in /vendor and /odm and so are there under a GSI too, over HIDL and AIDL alike:
//
//   com.android.systemui  doze_display_state_supported          the panel has DOZE
//   com.android.systemui  doze_suspend_display_state_supported  and DOZE_SUSPEND
//   android               config_powerDecoupleAutoSuspendModeFromDisplay
//                                                the CPU may suspend with the display not off
//
// All are false where no overlay says otherwise, as in Android itself.
#pragma once

#include <initializer_list>
#include <vector>

namespace igsi {

struct PanelSupport {
    bool suspend = false;      // an Always-On picture stays while the CPU suspends
    bool dozeSuspend = false;  // and the panel is to be put in DOZE_SUSPEND for that
};

inline PanelSupport panelSupport(bool doze, bool dozeSuspend, bool decoupled) {
    const bool suspend = doze && decoupled;
    return {suspend, suspend && dozeSuspend};
}

// One overlay's word on one value.
struct OverlayValue {
    int partition;  // a later one overrides
    int priority;   // within it, a higher one
    bool value;     // false too where it cannot be read
};

// What holds: the overlay that overrides the others; of equals that disagree, false.
inline bool overlaid(const std::vector<OverlayValue>& values) {
    const OverlayValue* best = nullptr;
    bool value = false;
    for (const OverlayValue& v : values) {
        if (!best || v.partition > best->partition ||
            (v.partition == best->partition && v.priority > best->priority)) {
            best = &v;
            value = v.value;
        } else if (v.partition == best->partition && v.priority == best->priority) {
            value = value && v.value;
        }
    }
    return value;
}

// Reads the static overlays under `dirs`, one a partition, in the order they override.
PanelSupport readPanelSupport(std::initializer_list<const char*> dirs);

}  // namespace igsi
