// SPDX-License-Identifier: GPL-3.0-or-later
// LVGL's settings for idroid-recovery; everything not here is LVGL's default.
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 32
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

// The screens are a phone's, three million pixels and more: draw with several threads.
#define LV_USE_OS LV_OS_PTHREAD
#define LV_DRAW_SW_DRAW_UNIT_CNT 4
#define LV_DRAW_THREAD_STACK_SIZE (256 * 1024)
#define LV_DEF_REFR_PERIOD 16

#define LV_USE_TINY_TTF 1
#define LV_TINY_TTF_CACHE_GLYPH_CNT 1024

// For the symbols the widgets draw (the keyboard's keys, Wi-Fi), which Inter has not.
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_48 1

// Off: tiny_ttf logs an error for every look-up of a symbol Inter has not, which then comes from
// the fallback font as intended.
#define LV_USE_LOG 0

#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0

#endif
