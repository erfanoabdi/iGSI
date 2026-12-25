// SPDX-License-Identifier: GPL-3.0-or-later
// A second screen: iOS's picture is shown on it too, upright and as large as it fits, and its
// sound goes there, in place of what DisplayManagerService and AudioService would do.
#pragma once
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <ui/Rect.h>

namespace igsi::extdisplay {

// The first external screen's size; false with none, or when turned off.
bool size(int* width, int* height);

// Watches for screens coming and going, and mirrors the layer `root` onto the first one.
// Binder's thread pool must run.
void start(const android::sp<android::SurfaceComposerClient>& client,
           const android::sp<android::SurfaceControl>& root);

// What iOS's picture covers on the phone's screen, and whether it lies on its side there.
void picture(const android::Rect& on_screen, bool turned);

// The panel's power, which the external screen follows.
void screen(bool on);

// iOS's interface orientation (layout.h, quarterTurns).
void orientation(int value);

}  // namespace igsi::extdisplay
