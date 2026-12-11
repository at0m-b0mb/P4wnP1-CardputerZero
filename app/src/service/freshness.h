/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * How old is what the screen is showing, and may it still be believed?
 *
 * A panel that reads the service once and then leaves the answer on screen is
 * quietly lying: "Service up" stays up long after the service has gone, and
 * every figure under it keeps its confident colour. The fix is not only to
 * poll — it is to say which of four situations we are in, because they call
 * for different words:
 *
 *   NeverReached  nothing has ever answered; there is nothing to show
 *   Live          the last read succeeded and is recent
 *   Stale         the last read succeeded but was a while ago, so the poll
 *                 itself may be wedged
 *   Lost          it answered before and does not now; the figures on screen
 *                 are last-known, not current, and must be labelled so
 *
 * Pure, so every transition can be tested without a clock or a socket.
 */

#pragma once

#include <cstdint>

namespace service {

enum class Liveness {
    NeverReached,
    Live,
    Stale,
    Lost,
};

struct Freshness {
    Liveness state = Liveness::NeverReached;
    int age_ms = 0;  // since the last SUCCESSFUL read; 0 when there has not been one
};

// stale_after_ms should be comfortably longer than the poll interval, so an
// ordinary gap between polls is not reported as a problem.
Freshness assess(bool ever_reached,
                 std::int64_t last_ok_ms,
                 bool last_attempt_ok,
                 std::int64_t now_ms,
                 int stale_after_ms);

// What the headline should say. Never "up" unless the most recent attempt
// actually succeeded.
const char* headline(Liveness state);

// --- one slow answer is not a lost service ---------------------------------
// Reported from the device (0.9.6): Status said "Service up" for a minute
// after boot, then "Lost the service" in red for five seconds, then up
// again. The engine's journal shows it never went away: one poll reached it
// three seconds late while the device was busy, past the panel's 1.2 s
// budget, and that ONE miss turned the headline red until the next poll.
//
// So a miss is confirmed before it is reported. The first unanswered poll
// keeps the headline as it was, and the panel asks again soon, with a longer
// budget. Only a second miss in a row means Lost. A service that really
// stops still turns red within about five seconds.
constexpr int kMissesBeforeLost = 2;
constexpr int kRetryAfterMissMs = 1000;   // the confirming poll comes this soon
constexpr int kRetryTimeoutMs = 2500;     // ...and may take this long to answer

// Feed one poll result. `misses` counts unanswered polls in a row and is
// updated here. Returns what assess() should be told as last_attempt_ok:
// false only once a miss has been confirmed.
bool record_attempt(bool answered, int& misses);

// True while a single miss is waiting for its confirming poll.
bool confirming(int misses);

// When the next poll should run, and how long it may take: soon and patient
// while confirming, the screen's ordinary interval and budget otherwise.
int next_poll_ms(int misses, int ordinary_ms);
int poll_timeout_ms(int misses, int ordinary_ms);

} // namespace service
