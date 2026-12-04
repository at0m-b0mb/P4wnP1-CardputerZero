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
};

bool load_application_config(const std::string& path,
                             ApplicationConfig& config,
                             std::string& error);
bool save_application_config(const std::string& path,
                             const ApplicationConfig& config,
                             std::string& error);

} // namespace app
