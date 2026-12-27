// SPDX-License-Identifier: GPL-3.0-or-later
// Where a system's picture goes on the screen, and how far it is turned there: the arithmetic
// of link.c's igsi_fit and igsi_turns, apart from Android (fit_test.cpp).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
#define IGSI_FIT constexpr
#else
#define IGSI_FIT static inline
#endif

struct IgsiBox {
  int left, top, right, bottom;
};

// The quarter turns, clockwise, that a picture is given on the screen: 0, 1 or 3.
// 1: a landscape picture (a Mac's, a TV's) on a screen held upright.
// 3: an iPad's on a tablet whose own way up is landscape. Its top is then at the screen's left,
//    which is how sensors/motion.h turns such a tablet's axes (portraitRotation): iPadOS, which
//    turns its interface by them, is upright whichever way the tablet is held.
// A picture less than 4:3 tall (a watch's, HomeView's) does not turn its interface, and stays
// upright. One at least 2:1 tall is a phone's, which igsi_fit_box gives the whole screen.
IGSI_FIT int igsi_fit_turns(uint32_t width, uint32_t height, int screen_width, int screen_height) {
  if (width > height) return screen_height > screen_width ? 1 : 0;
  if (screen_width <= screen_height || height >= 2 * width) return 0;
  return 3 * (uint64_t)height >= 4 * (uint64_t)width ? 3 : 0;
}

// The largest whole number whose square is not above n.
IGSI_FIT int64_t igsi_fit_root(int64_t n) {
  int64_t low = 0, high = 1 << 16;  // no screen is 65536 across
  while (high - low > 1) {
    const int64_t middle = (low + high) / 2;
    if (middle * middle <= n) low = middle;
    else high = middle;
  }
  return low;
}

// `round`: the screen is a circle (a watch's), and the picture's corners are to be in it.
IGSI_FIT struct IgsiBox igsi_fit_box(uint32_t width, uint32_t height, int screen_width, int screen_height,
                                     int round) {
  struct IgsiBox out = {0, 0, screen_width, screen_height};
  // A phone's picture, at least twice as tall as wide: the whole screen, with no bars.
  // igsi-boot gives iOS the screen's own shape, so nothing is stretched, save on screens
  // outside the shapes iOS can draw (19.5:9 to 22.5:9).
  if (!width || !height || height >= 2 * width) return out;
  // The other systems' (an iPad's, a watch's, a Mac's) keep their shape, with bars.
  const int turned = igsi_fit_turns(width, height, screen_width, screen_height) != 0;
  const int64_t w = turned ? height : width, h = turned ? width : height;
  int fit_width = screen_width, fit_height = (int)(screen_width * h / w);
  if (fit_height > screen_height) {
    fit_height = screen_height;
    fit_width = (int)(screen_height * w / h);
  }
  if (round) {
    // The picture's diagonal is the circle's diameter.
    const int64_t across = screen_width < screen_height ? screen_width : screen_height;
    fit_width = (int)igsi_fit_root(across * across * w * w / (w * w + h * h));
    fit_height = (int)(fit_width * h / w);
  }
  out.left = (screen_width - fit_width) / 2;
  out.top = (screen_height - fit_height) / 2;
  out.right = out.left + fit_width;
  out.bottom = out.top + fit_height;
  return out;
}

// A point of the screen, as a fraction (0..1 each way) of the box above, on the picture itself.
IGSI_FIT void igsi_fit_point(int turns, float across, float down, float* x, float* y) {
  *x = turns == 1 ? down : turns == 3 ? 1 - down : across;
  *y = turns == 1 ? 1 - across : turns == 3 ? across : down;
}
