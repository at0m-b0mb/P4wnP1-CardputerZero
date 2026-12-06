/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The first-run credential handoff, read from the panel user's side.
 *
 * The engine writes /var/lib/p4wnp1/firstboot-creds (0600 root) once, on first
 * boot. The panel runs as an unprivileged user and cannot read root files, so
 * a root helper (shipped in this package) copies that file down to
 *   $HOME/.config/p4wnp1_panel/firstrun-creds   (0600, owned by the user)
 * This module reads ONLY that per-user copy. It never touches the root
 * original and never reads the engine token.
 *
 * The file is a tiny `key=value` list with `#` comments, e.g.
 *   web_user=admin
 *   web_pass=<plaintext, shown once>
 *   wifi_ssid=<SSID>
 *   wifi_psk=<per-device key>
 *   erase=<path the root helper shreds on acknowledgement>
 * `erase=` lines are the root helper's business and are ignored here.
 */

#pragma once

#include <string>

namespace service {

struct FirstRunCreds {
    // True only when the file existed, was readable, and carried at least a
    // username. A fresh install that has already been acknowledged (file gone)
    // reads back present == false, which the onboarding treats as "no secret
    // left to show".
    bool present = false;
    std::string web_user;
    std::string web_pass;
    std::string wifi_ssid;
    std::string wifi_psk;
    std::string ssh_user;
    std::string ssh_pass;
};

// $P4WNP1_FIRSTRUN_CREDS if set (tests and the desktop sim), else
// $HOME/.config/p4wnp1_panel/firstrun-creds.
std::string default_firstrun_creds_path();

// The acknowledgement marker the root helper watches for before it shreds the
// root originals. $HOME/.config/p4wnp1_panel/firstrun-ack.
std::string default_firstrun_ack_path();

// Read and parse the per-user creds copy. Never throws; a missing or unreadable
// file yields { present = false }.
FirstRunCreds read_firstrun_creds(const std::string& path = default_firstrun_creds_path());

// Parse creds from already-loaded text. Exposed for testing without a file.
FirstRunCreds parse_firstrun_creds(const std::string& text);

// Acknowledge: write the ack marker that tells the root helper to shred the
// root originals AND the panel's own copy. The copy is left for the helper on
// purpose: it shreds, an unlink here would not. Returns false if the marker
// could not be written; `error`, when non-null, receives a human-readable
// reason.
bool acknowledge_firstrun(std::string* error = nullptr);

// True once the marker is written and until the root helper has acted on it
// (it removes the marker last).
bool firstrun_acknowledged();

// True while an admin password is waiting to be shown: the panel's copy exists,
// carries web_pass, and has not been acknowledged. "Handed down and not yet
// seen", whatever setup_shown says.
bool pending_firstrun_creds(const std::string& path = default_firstrun_creds_path());

} // namespace service
