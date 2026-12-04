/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "qr.h"

#include "lvgl.h"

#include <cstdint>

namespace view {

// wifi_qr_payload lives in qr_payload.cpp (no LVGL dependency, host-testable).

lv_obj_t* make_qr(lv_obj_t* parent, const std::string& payload, int size) {
#if LV_USE_QRCODE
    lv_obj_t* qr = lv_qrcode_create(parent);
    lv_qrcode_set_size(qr, size);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_qrcode_update(qr, payload.c_str(), static_cast<uint32_t>(payload.size()));
    // White padding around the dark modules so phone scanners find the quiet
    // zone even on a dark theme. The widget does not add it itself.
    lv_obj_set_style_bg_color(qr, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(qr, 4, 0);
    return qr;
#else
    (void)payload;
    (void)size;
    lv_obj_t* fallback = lv_label_create(parent);
    lv_label_set_text(fallback, "(QR disabled in this build)");
    return fallback;
#endif
}

} // namespace view
