/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "input_activity.h"

#include <chrono>

namespace service {

namespace {
using Clock = std::chrono::steady_clock;

// steady_clock, not the wall clock: NTP moves the wall clock seconds at a
// time a minute into a boot, which would make a just-pressed key look old
// (or far in the future). The panel's reading ages are measured the same way.
Clock::time_point g_last_key{};
bool g_seen_key = false;
} // namespace

void note_key_activity() {
    g_last_key = Clock::now();
    g_seen_key = true;
}

bool keys_recently_active() {
    if (!g_seen_key) {
        return false;
    }
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(
                           Clock::now() - g_last_key)
                           .count();
    return since < static_cast<long long>(kInputSettleMs);
}

bool skip_entry_fetch(bool have_data) {
    return have_data && keys_recently_active();
}

} // namespace service
