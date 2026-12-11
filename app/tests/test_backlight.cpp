/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "../src/service/backlight.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-62s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

void write_file(const std::string& path, const char* text) {
    FILE* f = std::fopen(path.c_str(), "w");
    std::fputs(text, f);
    std::fclose(f);
}

int read_file(const std::string& path) {
    int v = -999;
    FILE* f = std::fopen(path.c_str(), "r");
    if (f) {
        if (std::fscanf(f, "%d", &v) != 1) v = -998;
        std::fclose(f);
    }
    return v;
}

} // namespace

int main() {
    using namespace service;
    std::printf("Backlight\n\n  going dark for a shutdown\n");

    char tmpl[] = "/tmp/p4wnp1-backlight-XXXXXX";
    const std::string root = mkdtemp(tmpl);
    // Two backlights, out of name order on purpose: "b" must not win over "a".
    mkdir((root + "/b").c_str(), 0755);
    mkdir((root + "/a").c_str(), 0755);
    write_file(root + "/b/brightness", "40\n");
    write_file(root + "/a/brightness", "100\n");

    const int before = set_backlight(0, root);
    check(before == 100, "set_backlight returns what it replaced");
    check(read_file(root + "/a/brightness") == 0, "...and the backlight reads 0");
    check(read_file(root + "/b/brightness") == 40, "...the first by name, the other untouched");

    restore_backlight(before, root);
    check(read_file(root + "/a/brightness") == 100, "restore_backlight puts it back");

    restore_backlight(-1, root);
    check(read_file(root + "/a/brightness") == 100, "restoring -1 changes nothing");

    std::printf("\n  where there is no backlight\n");
    check(set_backlight(0, root + "/missing") == -1, "no backlight directory: -1, no crash");
    const std::string empty = root + "/empty";
    mkdir(empty.c_str(), 0755);
    check(set_backlight(0, empty) == -1, "an empty one: -1 as well");
    mkdir((empty + "/x").c_str(), 0755);
    check(set_backlight(0, empty) == -1, "a backlight with no brightness file: -1");

    std::system(("rm -rf '" + root + "'").c_str());
    std::printf("\n%s\n", failures == 0 ? "ALL BACKLIGHT CHECKS PASS" : "BACKLIGHT FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
