/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "backlight.h"

#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace service {

namespace {

// The brightness file of the first backlight, in name order so the choice is
// the same on every run. Empty when there is none.
std::string brightness_path(const std::string& root) {
    DIR* dir = opendir(root.c_str());
    if (!dir) {
        return {};
    }
    std::vector<std::string> names;
    while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name != "." && name != "..") {
            names.push_back(name);
        }
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        const std::string path = root + "/" + name + "/brightness";
        if (FILE* f = std::fopen(path.c_str(), "r")) {
            std::fclose(f);
            return path;
        }
    }
    return {};
}

bool read_int(const std::string& path, int& out) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) {
        return false;
    }
    const bool ok = std::fscanf(f, "%d", &out) == 1;
    std::fclose(f);
    return ok;
}

bool write_int(const std::string& path, int value) {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) {
        return false;
    }
    const bool ok = std::fprintf(f, "%d\n", value) > 0;
    return std::fclose(f) == 0 && ok;
}

} // namespace

int set_backlight(int value, const std::string& root) {
    const std::string path = brightness_path(root);
    int previous = -1;
    if (path.empty() || !read_int(path, previous) || previous < 0) {
        return -1;
    }
    if (!write_int(path, value)) {
        return -1;
    }
    return previous;
}

void restore_backlight(int previous, const std::string& root) {
    if (previous < 0) {
        return;
    }
    const std::string path = brightness_path(root);
    if (!path.empty()) {
        write_int(path, previous);
    }
}

} // namespace service
