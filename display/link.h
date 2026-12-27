// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <android/surface_control.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether a picture is turned a quarter, clockwise, on the screen: a landscape system's (a
// Mac's, a TV's) on a screen held upright.
int igsi_rotated(uint32_t width, uint32_t height, int screen_width, int screen_height);

// The quarter turns, clockwise, that a picture is given on the screen: 1 as above, 3 for an
// iPad's on a tablet whose own way up is landscape, else 0 (fit.h).
int igsi_turns(uint32_t width, uint32_t height, int screen_width, int screen_height);

// Whether the screen is a circle, as many watches' are: a picture is then small enough for its
// corners to show. Set before igsi_link_start.
void igsi_link_set_round(int round);

// Where a picture goes on the screen.
void igsi_fit(uint32_t width, uint32_t height, int screen_width, int screen_height, ARect* out);

// Listens for the GPU host and shows its frames on a child layer (z 1) of `parent`.
// `on_frame` is told, on the link's thread, of the first frame and of each change of size.
int igsi_link_start(ASurfaceControl* parent, int screen_width, int screen_height, int64_t period_ns,
                      void (*on_frame)(uint32_t width, uint32_t height));

// `call` is made on the link's thread before each frame reaches the screen, with no lock held.
// Set before igsi_link_start.
void igsi_link_set_on_activity(void (*call)(void));

// Whether the panel is on: the GPU host is told.
void igsi_link_set_powered(int on);

#ifdef __cplusplus
}
#endif
