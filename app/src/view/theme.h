/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "lvgl.h"

#include <cstddef>
#include <cstdint>
#include <string>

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
    // The cursor is the square the owner's piece stands on (docs/UI.md): a
    // light wash of the accent with a 3 px edge in it, square-cornered.
    lv_obj_set_style_bg_color(hl, accent, 0);
    lv_obj_set_style_bg_opa(hl, LV_OPA_20, 0);
    lv_obj_set_style_border_color(hl, accent, 0);
    lv_obj_set_style_border_width(hl, 3, 0);
    lv_obj_set_style_border_side(hl, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_align(hl, LV_ALIGN_TOP_LEFT, x, y - 1);
    lv_obj_move_background(hl);
    return hl;
}

// `text` without the characters `font` has no glyph for. The engine's default
// hotspot name starts with an emoji, which no face on the device carries, and
// LVGL draws a missing glyph as an empty box -- "▯P4wnP1" -- that reads as a
// rendering fault. Dropped rather than replaced: the phone's network list shows
// the full name, and a QR carries it exactly (build that from the raw value,
// never from this).
inline std::string displayable(const std::string& text, const lv_font_t* font) {
    if (!font) {
        return text;
    }
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        // UTF-8 by hand: LVGL's decoder lives in a private header.
        const std::size_t start = i;
        const auto b0 = static_cast<unsigned char>(text[i]);
        const std::size_t len = b0 < 0x80 ? 1 : (b0 >> 5) == 0x6 ? 2 : (b0 >> 4) == 0xE ? 3
                              : (b0 >> 3) == 0x1E ? 4 : 0;
        if (len == 0 || start + len > text.size()) {
            break; // malformed tail; stop rather than guess
        }
        uint32_t letter = len == 1 ? b0 : (b0 & (0xFF >> (len + 1)));
        for (std::size_t k = 1; k < len; ++k) {
            letter = (letter << 6) | (static_cast<unsigned char>(text[start + k]) & 0x3F);
        }
        i += len;
        // Emoji and their joiners are dropped outright. The glyph check alone
        // let them through on the device: its FreeType face answers "found"
        // for a letter it lacks and then draws .notdef, a crossed box, so the
        // hotspot read "[X]P4wnP1" there while the simulator's built-in font
        // dropped it correctly.
        const bool pictograph = (letter >= 0x1F000 && letter <= 0x1FAFF) ||
                                (letter >= 0x2600 && letter <= 0x27BF) ||
                                (letter >= 0xFE00 && letter <= 0xFE0F) ||
                                (letter >= 0xE0020 && letter <= 0xE007F) ||
                                letter == 0x200D;
        lv_font_glyph_dsc_t dsc;
        if (pictograph) {
            continue;
        }
        if (letter < 0x80 || lv_font_get_glyph_dsc(font, &dsc, letter, 0)) {
            out.append(text, start, i - start);
        }
    }
    return out;
}

// A thin track on the right edge of a list that has more rows than fit, with
// a thumb for the rows on screen: without it the rows below the fold (System's
// Reboot, Shut down, Uninstall) could not be guessed at. Draws nothing when
// everything fits.
inline void make_scroll_tick(lv_obj_t* parent, int top, int first, int visible, int count,
                             int pitch, lv_color_t track, lv_color_t thumb) {
    if (count <= visible || visible <= 0) {
        return;
    }
    const int height = visible * pitch;
    const auto bar = [&](int y, int h, lv_color_t c) {
        auto* o = lv_obj_create(parent);
        lv_obj_remove_style_all(o);
        lv_obj_set_size(o, 2, h);
        lv_obj_set_style_radius(o, 1, 0);
        lv_obj_set_style_bg_color(o, c, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_align(o, LV_ALIGN_TOP_RIGHT, -1, y);
    };
    bar(top, height, track);
    int h = height * visible / count;
    if (h < 6) h = 6;
    const int y = top + (height - h) * first / (count - visible);
    bar(y, h, thumb);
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
    // The board's two squares and the keycaps (docs/UI.md).
    lv_color_t square_light;
    lv_color_t square_dark;
    lv_color_t keycap;
    lv_color_t key_edge;
    lv_color_t key_legend;
};

ThemePalette palette(bool dark_mode);
void apply_lvgl_theme(lv_display_t* display, bool dark_mode, const lv_font_t* font = LV_FONT_DEFAULT);

} // namespace view
