/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * One QR builder, shared by the Network screen and the first-run onboarding so
 * the two cannot drift. Wraps LVGL's lv_qrcode with the white quiet-zone
 * padding phone scanners need, and falls back to a label when LVGL was built
 * without the widget.
 */

#pragma once

#include <string>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;

namespace view {

// WPA join string Android and iOS both scan natively:
//   WIFI:T:WPA;S:<ssid>;P:<psk>;;
// with the ZXing-spec backslash escaping of \ ; , : " in each field.
std::string wifi_qr_payload(const std::string& ssid, const std::string& psk);

// Create a QR code widget for `payload` under `parent`, `size` px square, with
// a white quiet-zone border. Returns the created object (unaligned; the caller
// positions it). When LVGL has no QR widget, returns a small label saying so,
// so the caller's layout still has something to place.
lv_obj_t* make_qr(lv_obj_t* parent, const std::string& payload, int size);

} // namespace view
