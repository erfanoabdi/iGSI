// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-display's external input devices: found, hot-plugged and read here, on a thread of
// their own, and sent on the panel link (core.h).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace igsi::input {

// Whether the node at `fd` is read here, and so not by igsi-display's own loop.
bool claims(int fd, const char* system);

// `send` takes whole records to the panel link; `picture` is iOS's picture's size as
// width << 32 | height, 0 before there is one.
void start(const char* system, int screenWidth, int screenHeight,
           void (*send)(const void* records, size_t size), uint64_t (*picture)());

// The panel link's: it began, it ended, or a header came that may be for a device.
void connected();
void closed();
void feedback(const uint32_t header[4]);

}  // namespace igsi::input
