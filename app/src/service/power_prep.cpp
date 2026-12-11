/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "power_prep.h"

#include <sys/stat.h>

namespace service {

bool interface_present(const char* name, const std::string& root) {
    if (!name || !*name) {
        return false;
    }
    struct stat st {};
    return stat((root + "/" + name).c_str(), &st) == 0;
}

} // namespace service
