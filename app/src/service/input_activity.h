/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Whether the operator is pressing keys right now.
 *
 * Every RPC this panel makes is synchronous and runs inside
 * lv_timer_handler() -- the same call that reads the keyboard. So a poll in
 * flight is time the device cannot even SEE a keypress, let alone act on it,
 * and holding Down to walk a list used to queue each step behind whatever
 * poll had just started. The web console has no such problem, which is why it
 * felt quicker than the panel on the same device.
 *
 * A poll that is skipped is not lost: its timer keeps its period and comes
 * round again, so the reading is at most one interval older. The pages that
 * care already say how old their reading is, so this cannot quietly show
 * stale figures as fresh ones.
 *
 * Deliberately free of LVGL: this is linked into the service library, which
 * knows nothing about the toolkit.
 */

#pragma once

#include <cstdint>

namespace service {

// Keys pressed within this long are "still going": about one comfortable
// key repeat, so a held arrow stays quiet while a deliberate single press
// lets the next poll through almost at once.
constexpr uint32_t kInputSettleMs = 350;

// Called for every key the panel handles.
void note_key_activity();

// True while a key was handled less than kInputSettleMs ago. Poll callbacks
// that make RPC calls return early on this; ones that only read sysfs (the
// USB link) are cheap and need not.
bool keys_recently_active();

// True when a screen being entered should SKIP its initial fetch.
//
// Tab destroys the current screen and builds the next one, and every screen
// fetched its data in build_content() -- about five blocking calls per press,
// all of them while the key is being handled. That, not the periodic polls,
// is what made walking the pages feel slow.
//
// Each screen keeps its data in file-static globals that outlive the screen
// object, so a page visited before can draw from the last visit at once and
// let its poll timer refresh when the operator settles. A page with nothing
// to draw yet still fetches: pass whether this page has data.
bool skip_entry_fetch(bool have_data);

} // namespace service
