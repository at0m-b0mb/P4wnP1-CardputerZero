/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Field reads that cannot throw. nlohmann's value() and get<T>() throw
 * type_error when a field has the wrong type ("ssid": null, a number where a
 * string was expected), nothing in the panel catches it, and an exception out
 * of an LVGL callback ends the process. The engine is trusted, but whatever
 * answers on 127.0.0.1:8000 while it is restarting is not. A wrong type reads
 * as the default, the same as a missing field.
 *
 * And nothing that comes out of a reply is unbounded. The response cap in
 * rpc_client.cpp is 1 MB, which is small for a download and enormous for a
 * label: thirteen stored names of 70,000 characters each fit under it, and
 * LVGL lays a line out in time that grows with the square of its length, so
 * that one reply froze the panel -- keyboard included -- for 39 s on a
 * desktop and far longer on the board. A million '[' cost 67 MB while it was
 * parsed. So: a reply is parsed to a fixed depth, a string read for display
 * is cut to a length the screen could never show anyway, a stored NAME that
 * is too long to be one is dropped rather than cut (a cut name is a different
 * name, and it is sent back to the engine to act on), and a list stops at a
 * count no device holds.
 */
#pragma once

#include "text_bounds.h"

#include <nlohmann/json.hpp>

#include <string>
#include <type_traits>

// The engine's deepest reply nests four levels.
inline constexpr int kMaxJsonDepth = 24;

// Parse a reply without throwing and without following it down: anything
// nested deeper than kMaxJsonDepth is discarded where it starts, so the cost
// of a reply is bounded by its size and not multiplied by its shape.
// is_discarded() on the result means the text was not JSON at all.
inline nlohmann::json parse_reply(const std::string& text) {
    using event_t = nlohmann::json::parse_event_t;
    const nlohmann::json::parser_callback_t shallow =
        [](int depth, event_t event, nlohmann::json&) {
            const bool opens = event == event_t::object_start || event == event_t::array_start;
            return !(opens && depth > kMaxJsonDepth);
        };
    return nlohmann::json::parse(text, shallow, false);
}

template <typename T>
T jv(const nlohmann::json& obj, const char* key, T fallback) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    if constexpr (std::is_same_v<T, bool>) {
        return it->is_boolean() ? it->template get<bool>() : fallback;
    } else if constexpr (std::is_same_v<T, std::string>) {
        // Display text, always: see clip_text.
        return it->is_string() ? clip_text(it->template get<std::string>()) : fallback;
    } else if constexpr (std::is_integral_v<T>) {
        return it->is_number_integer() ? it->template get<T>() : fallback;
    } else {
        static_assert(std::is_same_v<T, bool>, "jv: add the type");
        return fallback;
    }
}

inline std::string jv(const nlohmann::json& obj, const char* key, const char* fallback) {
    return jv<std::string>(obj, key, std::string(fallback));
}
