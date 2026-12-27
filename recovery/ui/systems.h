// SPDX-License-Identifier: GPL-3.0-or-later
// The systems iGSI can install: iDroid's, from its Device.java at the commit of the prebuilt
// fwprep. setup/main.go has what each is downloaded from.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace igsi {

struct System {
    // The name of its directory under /data/igsi, and of persist.igsi.system; the iPhone's,
    // which lies in /data/igsi itself, is empty. igsi-setup -target takes it.
    const char* key;
    const char* name;     // of the system
    const char* device;   // that it takes this one for
    const char* version;
    const char* build;
    const char* support;  // as iDroid's README has it
    const char* note;     // what differs here, shown before downloading
    long long download, needed;  // bytes
    // What fwprep's unpacking steps write, for the progress bar.
    double systemBytes, cryptexBytes;
};

constexpr System kSystems[] = {
        {"", "iOS", "iPhone 14", "27.2.1", "24B156", "The most complete", "",
         10813543753, 50000000000, 14.5e9, 6.4e9},
        {"pad", "iPadOS", "iPad mini (6th generation)", "27.2.1", "24B156", "Supported",
         "The picture keeps an iPad's shape: it has thin bars on most tablets, and wide ones on a "
         "phone.",
         10477987939, 50000000000, 14.5e9, 6.4e9},
        {"mac", "macOS", "MacBook Air (M1)", "27.2.1", "26B131", "Experimental",
         "Some apps and services do not work. Turn the device to landscape. Sign in as "
         "“darwin” with the password “darwin”: with the password field selected, hold Volume Up "
         "for two seconds to type it. There is no on-screen keyboard or external keyboard "
         "support here.",
         13723116709, 65000000000, 18e9, 6.44e9},
        {"watch", "watchOS", "Apple Watch Series 9", "27.2", "24S118", "Experimental",
         "Some apps and services do not work. The volume keys, or a watch's own crown or "
         "bezel, turn the Digital Crown, a tap below the picture presses it, and the power key "
         "is the side button.",
         5033204428, 24000000000, 11.2e9, 0},
        {"tv", "tvOS", "Apple TV 4K", "27.3", "24K312", "Experimental",
         "There is no sound. Turn the device to landscape; the whole screen is the remote: "
         "swipe to move, tap to select, hold for Home. Volume Down is Back.",
         4966055936, 26000000000, 12e9, 0},
        {"homeview", "HomeView", "Apple HomeView", "27.3", "24V669", "Experimental",
         "Some apps and services do not work. The picture is square.",
         7449132687, 29000000000, 13.3e9, 0},
};

// The one with this key; the iPhone for a key that is not known.
inline const System& systemFor(const std::string& key) {
    for (const auto& s : kSystems) {
        if (key == s.key) return s;
    }
    return kSystems[0];
}

// The systems as Recovery lists them: the one the image is made for first, then the others in
// their order.
inline std::vector<const System*> systemsFrom(const System& first) {
    std::vector<const System*> list;
    for (const auto& s : kSystems) list.push_back(&s);
    std::stable_partition(list.begin(), list.end(), [&](const System* s) { return s == &first; });
    return list;
}

// The least any system needs: what a phone must have to be of use at all.
constexpr long long kLeastNeeded = 24000000000;

// Where a system lives, under `data` (/data/igsi).
inline std::string systemDir(const std::string& data, const System& s) {
    return *s.key ? data + "/" + s.key : data;
}

}  // namespace igsi
