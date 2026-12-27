// SPDX-License-Identifier: GPL-3.0-or-later
// iOS's look on LVGL: the few pieces the recovery's screens are made of. Sizes are in
// points, of a screen 390 points wide; a watch's is 260.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "lvgl.h"

namespace ui {

constexpr uint32_t kBackground = 0xF2F2F7, kCard = 0xFFFFFF, kText = 0x000000,
                   kSecondary = 0x6C6C70, kBlue = 0x007AFF, kRed = 0xFF3B30,
                   kSeparator = 0xD1D1D6, kKeyboard = 0xD1D3D9;

struct Fonts {
    lv_font_t *largeTitle, *title, *body, *bold, *footnote, *key;
};

// `watch`: a small screen, maybe a circle. A page then scrolls as a whole, title and buttons
// too, so that each can be brought to the middle, where the screen is widest.
bool init(int width, int height, const char* fontDir, bool watch = false);
const Fonts& fonts();
int pt(float points);

// A new screen, made current: a navigation bar, a large title and a scrolling body.
struct Page {
    lv_obj_t* screen;
    lv_obj_t* body;    // a column; scrolls
    lv_obj_t* footer;  // a column at the bottom, for the buttons
};
Page page(const std::string& title, const std::string& back = "",
          std::function<void()> onBack = nullptr);

lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* font,
                uint32_t color = kText);
lv_obj_t* paragraph(lv_obj_t* parent, const std::string& text, const lv_font_t* font = nullptr,
                    uint32_t color = kSecondary);  // centred, wrapped, full width
lv_obj_t* card(lv_obj_t* parent);
// A row of a card: `left` text, `right` text or symbol; tappable with onTap.
lv_obj_t* row(lv_obj_t* card, const std::string& left, const std::string& right = "",
              std::function<void()> onTap = nullptr, uint32_t color = kText,
              const std::string& detail = "");
lv_obj_t* button(lv_obj_t* parent, const std::string& text, std::function<void()> onTap,
                 bool filled = true);
void onClick(lv_obj_t* obj, std::function<void()> f);
// A question over the current screen, with a destructive answer and Cancel.
void confirm(const std::string& title, const std::string& message, const std::string& action,
             std::function<void()> onYes);
// Choices over whatever screen is up, with Cancel; they stay when the screen under them
// changes. Called while one is up, it only takes it away.
struct Choice {
    std::string label;
    std::function<void()> chosen;
};
void sheet(const std::string& title, const std::vector<Choice>& choices);

}  // namespace ui
