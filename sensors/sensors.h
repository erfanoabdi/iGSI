// SPDX-License-Identifier: GPL-3.0-or-later
// The device's motion and light sensors for iOS, over the panel link (iDroid's
// kernel/hostlink.h). A sensor is on only while iOS asks for it and the screen is on.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace igsi::sensors {

// Sends whole records to the panel link; dropped where there is none.
using Send = void (*)(const void* records, size_t size);

// Once, with the screen's size. Starts a thread of its own.
void start(int width, int height, Send send);
// iOS wants a sample of `sensor` (hostlink.h's numbers) every `us` microseconds; 0: none.
void rate(uint32_t sensor, uint32_t us);
// The panel is on or off.
void screen(bool on);
// The link ended: a new one says again what it wants.
void closed();

}  // namespace igsi::sensors
