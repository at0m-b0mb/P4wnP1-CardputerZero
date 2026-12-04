/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The WPA QR payload, kept in its own translation unit with no LVGL dependency
 * so it can be unit-tested on the host without the UI toolkit.
 */

#include "qr.h"

namespace view {

std::string wifi_qr_payload(const std::string& ssid, const std::string& psk) {
    auto escape = [](const std::string& in) {
        std::string out;
        out.reserve(in.size() + 4);
        for (char c : in) {
            if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        return out;
    };
    return "WIFI:T:WPA;S:" + escape(ssid) + ";P:" + escape(psk) + ";;";
}

} // namespace view
