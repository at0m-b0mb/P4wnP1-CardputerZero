/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "lvgl.h"

namespace view {

constexpr int kScreenWidth    = 320;
constexpr int kScreenHeight   = 170;
constexpr int kTitleBarHeight = 30;
constexpr int kNavBarHeight   = 30;
constexpr int kContentHeight  = kScreenHeight - kTitleBarHeight - kNavBarHeight;

// Every list page shares one geometry: a caption, a rule, rows from kListTop
// at kListPitch, and an optional confirm/result band of kBandHeight pinned to
// the bottom. A list must stop above the band, never run underneath it.
constexpr int kListTop    = 22;
constexpr int kListPitch  = 14;
constexpr int kBandHeight = 36;
constexpr int list_rows_that_fit(bool band_showing) {
    return (kContentHeight - kListTop - (band_showing ? kBandHeight : 0)) / kListPitch;
}
static_assert(list_rows_that_fit(false) == 6 && list_rows_that_fit(true) == 3,
              "list geometry changed: recheck every list page");

// Lines inside the band. Each band label is given exactly the font's own line
// height: LONG_DOT needs a fixed height to clip a long message to one line,
// but a height smaller than the line box cuts off every descender (the
// 13px boxes on an 11px face drew "nothing" as "nothinq" and lost commas).
inline int band_line_height(const lv_font_t* font) {
    return lv_font_get_line_height(font);
}
inline int band_line_y(const lv_font_t* font, int line) {
    const int lh = band_line_height(font);
    int top = (kBandHeight - 2 * lh) / 2;
    if (top < 1) {
        top = 1;
    }
    return top + line * lh;
}

// The selection band behind the cursor row, shared by every list page so the
// cursor looks identical everywhere. Two things that were wrong when each page
// rolled its own: the band was kListPitch (14px) tall on a 12px face whose line
// box is ~16px, so it clipped the row's descenders and the brass left edge
// looked like a stub; and radius 2 rounded that edge shorter still. Here the
// band is the font's full line height and the left edge is square, so it is a
// clean full-height bar. The caller sets x/width (one column, or the whole row)
// and places it under the label with move_background.
inline lv_obj_t* make_selection_band(lv_obj_t* parent, int x, int y, int width,
                                     const lv_font_t* font, lv_color_t accent) {
    auto* hl = lv_obj_create(parent);
    lv_obj_remove_style_all(hl);
    lv_obj_set_size(hl, width, lv_font_get_line_height(font) + 1);
    lv_obj_set_style_radius(hl, 0, 0);
    lv_obj_set_style_bg_color(hl, accent, 0);
    lv_obj_set_style_bg_opa(hl, LV_OPA_30, 0);
    lv_obj_set_style_border_color(hl, accent, 0);
    lv_obj_set_style_border_width(hl, 2, 0);
    lv_obj_set_style_border_side(hl, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_align(hl, LV_ALIGN_TOP_LEFT, x, y - 1);
    lv_obj_move_background(hl);
    return hl;
}

// The first row to draw so the cursor stays on screen, centred when it can be.
constexpr int list_first_row(int cursor, int count, int visible) {
    if (count <= visible) {
        return 0;
    }
    int first = cursor - visible / 2;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    return first;
}

struct ThemePalette {
    lv_color_t background;
    lv_color_t surface;
    lv_color_t bar;
    lv_color_t button;
    lv_color_t border;
    lv_color_t text;
    lv_color_t text_secondary;
    lv_color_t text_disabled;
    // The one accent, in its two jobs: brass is legible as small text, shine
    // is a mark only and never sits behind words.
    lv_color_t brass;
    lv_color_t shine;
    lv_color_t success;
    lv_color_t warning;
    lv_color_t error;
};

ThemePalette palette(bool dark_mode);
void apply_lvgl_theme(lv_display_t* display, bool dark_mode, const lv_font_t* font = LV_FONT_DEFAULT);

} // namespace view
