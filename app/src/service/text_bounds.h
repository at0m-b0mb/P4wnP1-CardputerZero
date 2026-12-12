/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The limits on text the panel did not write: an engine reply, the install
 * helper's output. Nothing in here needs a library, so every reader of such
 * text can include it. json_safe.h says why the limits exist.
 */
#pragma once

#include <cstddef>
#include <string>

// Free text shown on a 320x170 screen: a label, an error, an SSID.
inline constexpr std::size_t kMaxTextBytes = 256;
// A stored item's name. The engine keeps scripts and images as files, so 255
// is the longest name that can exist; the rest are database keys typed by a
// person.
inline constexpr std::size_t kMaxNameBytes = 255;
// Entries in one listing, and running jobs.
inline constexpr std::size_t kMaxListItems = 1024;
// Cut to at most max_bytes, at a character boundary, and marked as cut. ASCII
// dots: the bundled face has no ellipsis glyph.
inline std::string clip_text(std::string s, std::size_t max_bytes = kMaxTextBytes) {
    if (s.size() <= max_bytes) {
        return s;
    }
    std::size_t cut = max_bytes > 3 ? max_bytes - 3 : 0;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
        --cut;  // never leave half a UTF-8 sequence
    }
    s.resize(cut);
    s += "...";
    return s;
}

// A name the panel can list, show and send back unchanged.
inline bool usable_name(const std::string& s) {
    return !s.empty() && s.size() <= kMaxNameBytes;
}
