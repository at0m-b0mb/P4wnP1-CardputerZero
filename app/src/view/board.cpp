/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "board.h"

#include "asset_manager.h"
#include "ui_const.h"

#include <cctype>
#include <string>
#include <vector>

namespace view::board {
namespace {

const lv_font_t* or_builtin(const lv_font_t* f, const lv_font_t* builtin) {
    return f ? f : builtin;
}

lv_obj_t* plain(lv_obj_t* parent) {
    auto* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

// A band's tag, so key_hints() can tell it is drawing into one.
int g_band_tag = 0;

} // namespace

Type type(app::AssetManager& a) {
    using app::StandardFontWeight;
    return Type{
        or_builtin(a.load_display_font(metric::kTextHeading), &lv_font_montserrat_16),
        or_builtin(a.load_display_font(15), &lv_font_montserrat_14),
        or_builtin(a.load_standard_font(metric::kTextLabel, StandardFontWeight::Regular),
                   &lv_font_montserrat_12),
        or_builtin(a.load_standard_font(metric::kTextValue, StandardFontWeight::Bold),
                   &lv_font_montserrat_12),
        or_builtin(a.load_standard_font(metric::kTextNote, StandardFontWeight::Regular),
                   &lv_font_montserrat_12),
        or_builtin(a.load_standard_font(metric::kTextCaps, StandardFontWeight::Bold),
                   &lv_font_montserrat_10),
        or_builtin(a.load_mono_font(metric::kTextMono), &lv_font_montserrat_12),
        or_builtin(a.load_standard_font(metric::kTextCaps, StandardFontWeight::Bold),
                   &lv_font_montserrat_10),
    };
}

lv_obj_t* text(lv_obj_t* parent, const char* s, const lv_font_t* font, lv_color_t colour,
               int x, int y) {
    auto* l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, colour, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

lv_obj_t* line(lv_obj_t* parent, const char* s, const lv_font_t* font, lv_color_t colour,
               int x, int y, int width) {
    auto* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, colour, 0);
    lv_obj_set_width(l, width);
    lv_obj_set_height(l, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_label_set_text(l, s);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

lv_obj_t* caption(lv_obj_t* parent, const char* s, const Type& t, const ThemePalette& p,
                  int x, int y) {
    std::string upper(s);
    for (auto& c : upper) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    auto* l = text(parent, upper.c_str(), t.caps, p.brass, x, y);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    return l;
}

lv_obj_t* rule(lv_obj_t* parent, int x, int y, int width, lv_color_t colour, int height) {
    auto* r = plain(parent);
    lv_obj_set_size(r, width, height);
    lv_obj_set_style_bg_color(r, colour, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_align(r, LV_ALIGN_TOP_LEFT, x, y);
    return r;
}

void rank(lv_obj_t* parent, int x, int y, int count, int side, const ThemePalette& p,
          int lit_index, int lit_count, bool fault) {
    for (int i = 0; i < count; ++i) {
        auto* sq = plain(parent);
        lv_obj_set_size(sq, side, side);
        lv_obj_align(sq, LV_ALIGN_TOP_LEFT, x + i * side, y);
        const bool lit = lit_index >= 0 ? i == lit_index : i < lit_count;
        // a1 is a dark square, so the rank starts dark.
        lv_color_t c = (i % 2 == 0) ? p.square_dark : p.square_light;
        if (lit) {
            c = fault ? p.error : p.shine;
        }
        lv_obj_set_style_bg_color(sq, c, 0);
        lv_obj_set_style_bg_opa(sq, LV_OPA_COVER, 0);
    }
    // The board's edge, a hairline in the dark square's colour, so the light
    // squares still read as squares against a ground nearly their colour.
    auto* edge = plain(parent);
    lv_obj_set_size(edge, count * side + 2, side + 2);
    lv_obj_align(edge, LV_ALIGN_TOP_LEFT, x - 1, y - 1);
    lv_obj_set_style_bg_opa(edge, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(edge, p.square_dark, 0);
    lv_obj_set_style_border_width(edge, 1, 0);
}

lv_obj_t* piece(lv_obj_t* parent, int x, int y, int d, Piece kind, const ThemePalette& p) {
    auto* o = plain(parent);
    lv_obj_set_size(o, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(o, LV_ALIGN_TOP_LEFT, x, y);
    if (kind == Piece::Off) {
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(o, p.text_disabled, 0);
        lv_obj_set_style_border_width(o, 1, 0);
        return o;
    }
    lv_color_t c = p.shine;
    switch (kind) {
        case Piece::Live:    c = p.success; break;
        case Piece::Waiting: c = p.warning; break;
        case Piece::Fault:   c = p.error;   break;
        default:             break;
    }
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t* clock(lv_obj_t* parent, int x, int y, int d, const ThemePalette& p) {
    auto* arc = lv_arc_create(parent);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, d, d);
    lv_obj_align(arc, LV_ALIGN_TOP_LEFT, x, y);
    lv_arc_set_rotation(arc, 270);  // twelve o'clock, like a clock face
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_range(arc, 0, 1000);
    lv_arc_set_value(arc, 0);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc, 2, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, p.border, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 2, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, p.brass, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    // The hand's pivot: a dot in the middle, so it reads as a dial.
    auto* pivot = plain(arc);
    lv_obj_set_size(pivot, 2, 2);
    lv_obj_set_style_radius(pivot, 1, 0);
    lv_obj_set_style_bg_color(pivot, p.text_secondary, 0);
    lv_obj_set_style_bg_opa(pivot, LV_OPA_COVER, 0);
    lv_obj_center(pivot);
    return arc;
}

void set_clock(lv_obj_t* clock, int age_ms, int limit_ms, bool lost, const ThemePalette& p) {
    if (!clock || !lv_obj_is_valid(clock) || limit_ms <= 0) {
        return;
    }
    const bool fallen = age_ms >= limit_ms;
    const int value = fallen ? 1000 : (age_ms < 0 ? 0 : age_ms * 1000 / limit_ms);
    lv_arc_set_value(clock, value);
    const lv_color_t c = lost ? p.error : (fallen ? p.warning : p.brass);
    lv_obj_set_style_arc_color(clock, c, LV_PART_INDICATOR);
}

void style_keycap(lv_obj_t* label, const Type& t, const ThemePalette& p) {
    lv_obj_set_style_text_font(label, t.key, 0);
    lv_obj_set_style_text_color(label, p.key_legend, 0);
    lv_obj_set_style_bg_color(label, p.keycap, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(label, p.key_edge, 0);
    lv_obj_set_style_border_width(label, 1, 0);
    lv_obj_set_style_radius(label, 3, 0);
    lv_obj_set_style_pad_hor(label, 4, 0);
    // Centre the INK, not the line box. A label draws from the top of its
    // content box, and the line box always keeps descender room under the
    // baseline -- room that "Esc", "Tab", "Del" and every other legend here
    // leaves empty, because none of them has a descender. Padding the two
    // sides equally therefore sits every legend high in its cap, with the
    // slack showing as a gap along the bottom edge. Giving the top half the
    // descent back puts the glyphs on the cap's middle.
    const int descent = t.key ? t.key->base_line : 0;
    const int lift = (descent + 1) / 2;
    lv_obj_set_style_pad_top(label, lift, 0);
    lv_obj_set_style_pad_bottom(label, 0, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    // A one-letter key is at least as wide as it is tall: a cap, not a tag.
    const int h = lv_font_get_line_height(t.key) + lift;
    lv_obj_set_style_min_width(label, h + 2, 0);
}

lv_obj_t* keycap(lv_obj_t* parent, const char* legend, const Type& t, const ThemePalette& p) {
    auto* l = lv_label_create(parent);
    lv_label_set_text(l, legend);
    style_keycap(l, t, p);
    return l;
}

lv_obj_t* key_hints(lv_obj_t* parent, const char* spec, const Type& t, const ThemePalette& p,
                    int x, int y) {
    // Keys in a band mean the band is asking: its top rule becomes the gold
    // "your move" rule (docs/UI.md, "the band").
    if (parent && lv_obj_get_user_data(parent) == &g_band_tag && lv_obj_get_child_count(parent) > 0) {
        auto* top = lv_obj_get_child(parent, 0);
        lv_obj_set_height(top, 2);
        lv_obj_set_style_bg_color(top, p.shine, 0);
    }
    auto* row = plain(parent);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 4, 0);
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, x, y);

    // Split on runs of two or more spaces.
    std::vector<std::string> hints;
    const std::string s(spec ? spec : "");
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        std::size_t end = i;
        while (end < s.size() && !(s[end] == ' ' && end + 1 < s.size() && s[end + 1] == ' ')) {
            ++end;
        }
        std::string h = s.substr(i, end - i);
        while (!h.empty() && h.back() == ' ') h.pop_back();
        if (!h.empty()) hints.push_back(h);
        i = end;
    }
    bool first = true;
    for (const auto& h : hints) {
        const std::size_t sp = h.find(' ');
        const std::string key = h.substr(0, sp);
        const std::string word = sp == std::string::npos ? "" : h.substr(sp + 1);
        auto* cap = keycap(row, key.c_str(), t, p);
        if (!first) {
            lv_obj_set_style_margin_left(cap, 8, 0);
        }
        first = false;
        if (!word.empty()) {
            auto* w = lv_label_create(row);
            lv_label_set_text(w, word.c_str());
            lv_obj_set_style_text_font(w, t.note, 0);
            lv_obj_set_style_text_color(w, p.text_secondary, 0);
        }
    }
    return row;
}

lv_obj_t* head(lv_obj_t* parent, const char* caption_text, const char* state,
               lv_color_t state_colour, const Type& t, const ThemePalette& p, Piece mark) {
    caption(parent, caption_text, t, p, metric::kGutter, 4);
    auto* right = lv_label_create(parent);
    lv_label_set_text(right, state ? state : "");
    lv_obj_set_style_text_font(right, t.note, 0);
    lv_obj_set_style_text_color(right, state_colour, 0);
    lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 2);
    if (mark != Piece::Off && state && state[0]) {
        lv_obj_update_layout(right);
        const int w = lv_obj_get_width(right);
        const int lh = lv_font_get_line_height(t.note);
        piece(parent, kScreenWidth - metric::kGutter - w - 10, 2 + (lh - 6) / 2, 6, mark, p);
    }
    rule(parent, metric::kGutter, kListTop - 3, kScreenWidth - metric::kGutter * 2, p.border);
    return right;
}

void setting(lv_obj_t* parent, int y, bool on, const Type& t, const ThemePalette& p, int right) {
    constexpr int kD = 7;
    const int lh = lv_font_get_line_height(t.text);
    const int px = kScreenWidth - right - kD;
    piece(parent, px, y + (lh - kD) / 2, kD, on ? Piece::On : Piece::Off, p);
    auto* word = lv_label_create(parent);
    lv_label_set_text(word, on ? "on" : "off");
    lv_obj_set_style_text_font(word, t.note, 0);
    lv_obj_set_style_text_color(word, on ? p.brass : p.text_disabled, 0);
    lv_obj_align(word, LV_ALIGN_TOP_RIGHT, -(right + kD + 4), y + 1);
}

lv_obj_t* band(lv_obj_t* parent, const ThemePalette& p, bool question) {
    auto* b = plain(parent);
    lv_obj_set_size(b, kScreenWidth, kBandHeight);
    lv_obj_set_style_bg_color(b, p.surface, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_user_data(b, &g_band_tag);
    if (question) {
        rule(b, 0, 0, kScreenWidth, p.shine, 2);
    }
    else {
        rule(b, 0, 0, kScreenWidth, p.border, 1);
    }
    return b;
}

} // namespace view::board
