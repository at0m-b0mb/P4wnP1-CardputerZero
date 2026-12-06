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
 */
#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <type_traits>

template <typename T>
T jv(const nlohmann::json& obj, const char* key, T fallback) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    if constexpr (std::is_same_v<T, bool>) {
        return it->is_boolean() ? it->template get<bool>() : fallback;
    } else if constexpr (std::is_same_v<T, std::string>) {
        return it->is_string() ? it->template get<std::string>() : fallback;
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
