/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <string>

namespace app {

struct ApplicationConfig {
    bool dark_mode = false;
    // False until the first-run setup overlay has been shown and dismissed.
    // Persisted so the walkthrough appears exactly once per install, in the
    // same [application] section as dark_mode.
    bool setup_shown = false;
    // Which Wi-Fi posture the device should hold, persisted so it comes back
    // the same way every boot. The authoritative record of the operator's
    // choice: the root-side netmode helper reads it at boot and applies it.
    //   "normal" -- plain station on the existing/home Wi-Fi (default).
    //   "share"  -- station PLUS an internet-sharing AP (uap0) that reuses the
    //               engine's AP identity, so the onboarding QR joins it.
    // Unknown values load as "normal" rather than failing, so a hand-edited or
    // newer config never bricks the panel.
    std::string network_mode = "normal";
};

bool load_application_config(const std::string& path,
                             ApplicationConfig& config,
                             std::string& error);
bool save_application_config(const std::string& path,
                             const ApplicationConfig& config,
                             std::string& error);

} // namespace app
