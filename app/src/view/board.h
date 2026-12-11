/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The panel's design language in code: the pieces every screen draws with.
 * docs/UI.md says what each one means and where it may appear; a screen never
 * draws one of these by hand.
 */

#pragma once

#include "theme.h"

#include "lvgl.h"

namespace app {
class AssetManager;
}

namespace view::board {

// The type roles (docs/UI.md, "Type"). Never null: each falls back to a
// built-in face.
struct Type {
    const lv_font_t* heading;  // serif 17: page titles, the Status headline
    const lv_font_t* figure;   // serif 15: a count that is the point of a page
    const lv_font_t* text;     // Inter 12: rows, sentences
    const lv_font_t* strong;   // Inter SemiBold 12: a row that is on or chosen
    const lv_font_t* note;     // Inter 11: footers, the band's message
    const lv_font_t* caps;     // Inter SemiBold 10, tracked: captions, row names
    const lv_font_t* mono;     // JetBrains Mono 11: values quoted exactly
    const lv_font_t* key;      // Inter SemiBold 10: keycap legends
};
Type type(app::AssetManager& assets);

// A plain label at (x, y), top-left aligned.
lv_obj_t* text(lv_obj_t* parent, const char* s, const lv_font_t* font, lv_color_t colour,
               int x, int y);
// The same, one line, clipped with dots to `width`. Width, long mode and
// height are set BEFORE the text, or LONG_DOT measures against the content
// and the label wraps instead (the "RNDIS net" bleed of 0.6.x).
lv_obj_t* line(lv_obj_t* parent, const char* s, const lv_font_t* font, lv_color_t colour,
               int x, int y, int width);

// A caption: small capitals in brass with 1 px tracking. Names a row or a
// group; never a sentence.
lv_obj_t* caption(lv_obj_t* parent, const char* s, const Type& t, const ThemePalette& p,
                  int x, int y);

// A hairline (or a heavier rule) of `colour`.
lv_obj_t* rule(lv_obj_t* parent, int x, int y, int width, lv_color_t colour, int height = 1);

// --- motif 1: the rank --------------------------------------------------
// One rank of a chessboard: `count` squares of `side` px, alternating light
// and dark, starting dark at a1 like a real board. The first `lit` squares
// (or only square `lit_index`, when it is >= 0) are struck in shine. In the
// title bar it says which page of eight this is; on Cable, how many of the
// gadget's endpoints are spent. `fault` strikes the lit squares in error.
void rank(lv_obj_t* parent, int x, int y, int count, int side, const ThemePalette& p,
          int lit_index, int lit_count = 0, bool fault = false);

// --- motif 2: the pieces ------------------------------------------------
// A round mark of diameter `d`: a piece on its square. Solid means present
// (on, running, deployed); a ring means the square is empty (off, stopped).
// Colour then says which kind of present: gold for on, green for live, amber
// for waiting on you, red for refused.
enum class Piece { On, Off, Live, Waiting, Fault };
lv_obj_t* piece(lv_obj_t* parent, int x, int y, int d, Piece kind, const ThemePalette& p);

// --- motif 3: the clock -------------------------------------------------
// A chess clock's face for the age of a reading: the ring fills as the
// reading ages toward `limit_ms`, and the flag falls (the ring turns warning,
// then error) once it is past it. Real time, so it is the one thing on the
// Status page that moves.
lv_obj_t* clock(lv_obj_t* parent, int x, int y, int d, const ThemePalette& p);
void set_clock(lv_obj_t* clock, int age_ms, int limit_ms, bool lost, const ThemePalette& p);

// --- keys ---------------------------------------------------------------
// A keycap: the legend on a dark cap, like the CardputerZero's own keys.
void style_keycap(lv_obj_t* label, const Type& t, const ThemePalette& p);
lv_obj_t* keycap(lv_obj_t* parent, const char* legend, const Type& t, const ThemePalette& p);
// "Y deploy    N cancel": each group of two or more spaces separates one
// hint; a hint's first word is the key, the rest what it does. Drawn as caps
// and words in a row from (x, y); returns the row.
lv_obj_t* key_hints(lv_obj_t* parent, const char* spec, const Type& t, const ThemePalette& p,
                    int x, int y);

// --- the page head ------------------------------------------------------
// The top line of a list page: a caption on the left, a short state on the
// right (with a piece before it when `mark` is not Off), and the hairline
// under both at kListTop - 3. Returns the right-hand label.
lv_obj_t* head(lv_obj_t* parent, const char* caption_text, const char* state,
               lv_color_t state_colour, const Type& t, const ThemePalette& p,
               Piece mark = Piece::Off);

// A row's on/off at the right edge, (`right` px in from the edge): the word,
// then the piece. Used where a row is a setting rather than a thing.
void setting(lv_obj_t* parent, int y, bool on, const Type& t, const ThemePalette& p,
             int right = 10);

// --- the band -----------------------------------------------------------
// The panel at the foot of a page for a moment that wants the owner: a
// question (a 2 px gold rule on top: "your move") or an outcome (a hairline).
// kBandHeight tall, full width, on the card colour, pinned to the bottom.
lv_obj_t* band(lv_obj_t* parent, const ThemePalette& p, bool question);

} // namespace view::board
