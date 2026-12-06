/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::screenshot {

struct CaptureResult {
    bool success{false};
    std::string path;
    std::string error;
};

CaptureResult capture_active_screen();

// What a viewer of the display sees -- the screen with the top layer (popups,
// walkthrough, toasts) folded in -- as tightly packed RGB rows. LVGL thread
// only. For the web console's remote mirror.
bool capture_rgb(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height);

// Tightly packed RGB rows -> PNG bytes, in memory. Thread-safe (no LVGL).
bool encode_png_rgb(const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height,
                    std::vector<uint8_t>& out);

} // namespace platform::screenshot
