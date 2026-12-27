// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.h"

#include <android-base/file.h>
#include <log/log.h>

namespace ui {
namespace {

float gScale = 1;
bool gWatch = false;
Fonts gFonts;
std::string gRegular, gSemiBold, gBold;  // the font files, which tiny_ttf reads in place

lv_font_t* font(const std::string& data, float points) {
    lv_font_t* f = lv_tiny_ttf_create_data(data.data(), data.size(), pt(points));
    if (f) f->fallback = &lv_font_montserrat_48;
    return f;
}

void plain(lv_obj_t* o) {
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
}

lv_obj_t* column(lv_obj_t* parent, float gap) {
    lv_obj_t* o = lv_obj_create(parent);
    plain(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, pt(gap), 0);
    return o;
}

void scrolls(lv_obj_t* o) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
}

// The box of a question or of choices, in the middle of `dim`.
lv_obj_t* dialog(lv_obj_t* dim, float gap) {
    lv_obj_t* box = column(dim, gap);
    lv_obj_set_width(box, pt(gWatch ? 200 : 300));
    if (gWatch) {
        lv_obj_set_style_max_height(box, LV_PCT(80), 0);
        scrolls(box);
    }
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(kCard), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, pt(14), 0);
    lv_obj_set_style_pad_all(box, pt(18), 0);
    return box;
}

}  // namespace

int pt(float points) {
    return static_cast<int>(points * gScale + 0.5f);
}

const Fonts& fonts() {
    return gFonts;
}

bool init(int width, int height, const char* fontDir, bool watch) {
    gWatch = watch;
    gScale = width / (watch ? 260.0f : 390.0f);
    // A screen that is not tall, a tablet's, goes by its height.
    if (!watch && height / gScale < 720) gScale = height / 720.0f;
    const std::string dir = fontDir;
    if (!android::base::ReadFileToString(dir + "/Inter-Regular.ttf", &gRegular) ||
        !android::base::ReadFileToString(dir + "/Inter-SemiBold.ttf", &gSemiBold) ||
        !android::base::ReadFileToString(dir + "/Inter-Bold.ttf", &gBold)) {
        ALOGE("no fonts in %s", fontDir);
        return false;
    }
    lv_display_set_dpi(lv_display_get_default(), static_cast<int>(160 * gScale));
    gFonts = {font(gBold, watch ? 22 : 34), font(gSemiBold, 20), font(gRegular, 17),
              font(gSemiBold, 17),          font(gRegular, 13),  font(gRegular, watch ? 15 : 23)};
    return gFonts.largeTitle && gFonts.key;
}

void onClick(lv_obj_t* obj, std::function<void()> f) {
    auto* held = new std::function<void()>(std::move(f));
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                // A copy: the function may delete the object, and itself with it.
                auto f = *static_cast<std::function<void()>*>(lv_event_get_user_data(e));
                f();
            },
            LV_EVENT_CLICKED, held);
    lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                delete static_cast<std::function<void()>*>(lv_event_get_user_data(e));
            },
            LV_EVENT_DELETE, held);
}

lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* f, uint32_t color) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text.c_str());
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

lv_obj_t* paragraph(lv_obj_t* parent, const std::string& text, const lv_font_t* f,
                    uint32_t color) {
    lv_obj_t* l = label(parent, text, f ? f : gFonts.body, color);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, pt(3), 0);
    return l;
}

Page page(const std::string& title, const std::string& back, std::function<void()> onBack) {
    lv_obj_t* old = lv_screen_active();
    lv_obj_t* s = lv_obj_create(nullptr);
    plain(s);
    lv_obj_set_style_bg_color(s, lv_color_hex(kBackground), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s, pt(gWatch ? 24 : 16), 0);
    if (gWatch) {
        lv_obj_set_style_pad_bottom(s, pt(60), 0);
        scrolls(s);
    }

    lv_obj_t* bar = lv_obj_create(s);
    plain(bar);
    lv_obj_set_size(bar, LV_PCT(100), pt(gWatch ? 60 : 92));
    if (!back.empty()) {
        lv_obj_t* b = label(bar, LV_SYMBOL_LEFT "  " + back, gFonts.body, kBlue);
        lv_obj_align(b, gWatch ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_BOTTOM_LEFT, 0, -pt(8));
        lv_obj_set_ext_click_area(b, pt(20));
        onClick(b, std::move(onBack));
    }

    lv_obj_t* t = label(s, title, gFonts.largeTitle, kText);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_pad_bottom(t, pt(12), 0);
    if (gWatch) lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t* body = column(s, 14);
    if (!gWatch) {
        lv_obj_set_flex_grow(body, 1);
        scrolls(body);
    }

    lv_obj_t* footer = column(s, 6);
    lv_obj_set_style_pad_top(footer, pt(10), 0);
    lv_obj_set_style_pad_bottom(footer, pt(28), 0);

    lv_screen_load(s);
    // Not at once: an event of the old screen's may be running.
    if (old) lv_obj_delete_async(old);
    return {s, body, footer};
}

lv_obj_t* card(lv_obj_t* parent) {
    lv_obj_t* c = column(parent, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(kCard), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, pt(12), 0);
    lv_obj_set_style_pad_left(c, pt(16), 0);
    return c;
}

lv_obj_t* row(lv_obj_t* c, const std::string& left, const std::string& right,
              std::function<void()> onTap, uint32_t color, const std::string& detail) {
    lv_obj_t* r = lv_obj_create(c);
    plain(r);
    lv_obj_set_size(r, LV_PCT(100), pt(detail.empty() ? 48 : 60));
    lv_obj_set_style_pad_right(r, pt(16), 0);
    if (lv_obj_get_index(r) > 0) {
        lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(r, pt(0.5f) ? pt(0.5f) : 1, 0);
        lv_obj_set_style_border_color(r, lv_color_hex(kSeparator), 0);
    }
    lv_obj_t* rl = right.empty() ? nullptr : label(r, right, gFonts.body, kSecondary);
    if (rl) lv_obj_align(rl, LV_ALIGN_RIGHT_MID, 0, 0);
    // The left text takes what the right one leaves, and ends in dots.
    lv_obj_update_layout(r);
    lv_obj_t* l = label(r, left, gFonts.body, color);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, lv_obj_get_content_width(r) - (rl ? lv_obj_get_width(rl) + pt(12) : 0),
                    lv_font_get_line_height(gFonts.body));
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, detail.empty() ? 0 : -pt(9));
    if (!detail.empty()) {
        lv_obj_align(label(r, detail, gFonts.footnote, kSecondary), LV_ALIGN_LEFT_MID, 0, pt(13));
    }
    if (onTap) {
        lv_obj_set_style_bg_color(r, lv_color_hex(kSeparator), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, LV_OPA_50, LV_STATE_PRESSED);
        onClick(r, std::move(onTap));
    }
    return r;
}

lv_obj_t* button(lv_obj_t* parent, const std::string& text, std::function<void()> onTap,
                 bool filled) {
    lv_obj_t* b = lv_obj_create(parent);
    plain(b);
    lv_obj_set_size(b, LV_PCT(100), pt(50));
    lv_obj_set_style_radius(b, pt(14), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(kBlue), 0);
    lv_obj_set_style_bg_opa(b, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_opa(b, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_center(label(b, text, filled ? gFonts.bold : gFonts.body, filled ? 0xFFFFFF : kBlue));
    onClick(b, std::move(onTap));
    return b;
}

void confirm(const std::string& title, const std::string& message, const std::string& action,
             std::function<void()> onYes) {
    // A watch's page scrolls, and would take this with it.
    lv_obj_t* dim = lv_obj_create(gWatch ? lv_layer_top() : lv_screen_active());
    plain(dim);
    lv_obj_add_flag(dim, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_IGNORE_LAYOUT |
                                                    LV_OBJ_FLAG_CLICKABLE));
    lv_obj_set_size(dim, lv_display_get_horizontal_resolution(nullptr),
                    lv_display_get_vertical_resolution(nullptr));
    if (!gWatch) lv_obj_set_pos(dim, -pt(16), 0);
    lv_obj_set_style_bg_color(dim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dim, LV_OPA_40, 0);
    lv_obj_t* box = dialog(dim, 10);
    paragraph(box, title, gFonts.bold, kText);
    paragraph(box, message, gFonts.footnote, kText);
    lv_obj_t* yes = button(box, action, [dim, onYes] {
        lv_obj_delete_async(dim);
        onYes();
    });
    lv_obj_set_style_bg_color(yes, lv_color_hex(kRed), 0);
    button(box, "Cancel", [dim] { lv_obj_delete_async(dim); }, false);
}

void sheet(const std::string& title, const std::vector<Choice>& choices) {
    static lv_obj_t* open = nullptr;
    if (open) {
        lv_obj_delete_async(open);
        open = nullptr;
        return;
    }
    lv_obj_t* dim = lv_obj_create(lv_layer_top());
    open = dim;
    plain(dim);
    lv_obj_add_flag(dim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(dim, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(dim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dim, LV_OPA_40, 0);
    lv_obj_t* box = dialog(dim, 8);
    paragraph(box, title, gFonts.bold, kText);
    for (const auto& c : choices) {
        button(box, c.label, [chosen = c.chosen] {
            sheet("", {});
            chosen();
        });
    }
    button(box, "Cancel", [] { sheet("", {}); }, false);
}

}  // namespace ui
