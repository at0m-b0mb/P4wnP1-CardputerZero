/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "token_source.h"
#include "dev_env.h"

#include <cstdlib>
#include <string>
#include <unistd.h>

namespace service {
namespace {

constexpr const char* kRootToken = "/run/p4wnp1/local.token";

bool readable(const std::string& path) {
    // R_OK rather than opening the file: cheaper, no file handle leaked if
    // the caller also opens it a moment later, and it matches the semantics
    // of the question ("can this process read it?").
    return !path.empty() && ::access(path.c_str(), R_OK) == 0;
}

} // namespace

std::string default_token_path() {
    if (const char* env = dev_getenv("P4WNP1_TOKEN"); env && env[0] != '\0') {
        // Env wins unconditionally. Tests and the demo wrapper rely on this;
        // whether the file behind it is readable is the operator's call, not
        // ours.
        return env;
    }

    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        std::string per_user = std::string(home) + "/.config/p4wnp1_panel/token";
        if (readable(per_user)) {
            return per_user;
        }
    }

    return kRootToken;
}

} // namespace service
