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

// What D does on the Cable page. D picks the drive's disk, and only while
// Mass storage is on: with it off, D used to step a disk that the deploy then
// left out, so it said "Deployed" and no drive ever appeared on the computer.
// Now D does nothing until Mass storage is ticked (the footer offers D only
// then). On, D steps each image in turn, then an empty drive. With no images
// there is nothing to pick. `index` -1 is the empty drive.
struct DiskPick {
    bool changed;
    int index;
};

inline DiskPick pick_disk(std::int32_t mask, std::int32_t ums_bit, int index, int disk_count) {
    if ((mask & ums_bit) == 0 || disk_count <= 0) {
        return {false, index};
    }
    return {true, (index + 1 >= disk_count) ? -1 : index + 1};
}

} // namespace screen
