/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <cstdint>

namespace screen {

// What an open Cable page does with a fresh reading of the deployed
// functions. `selection` is what the toggles show, `shown` the deployed mask
// the page last read (-1: none yet), `fresh` the new reading. A selection that
// still equals the old reading has no edits of the owner's in it, so it
// follows the cable (a deploy from the web console shows up on the device at
// once); one the owner has changed and not deployed is left alone. Kept free
// of LVGL so the host tests can check it.
inline std::int32_t follow_cable(std::int32_t selection, std::int32_t shown, std::int32_t fresh) {
    if (shown < 0 || selection == shown) {
        return fresh;
    }
    return selection;
}

} // namespace screen
