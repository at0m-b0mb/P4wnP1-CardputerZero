/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "../src/service/power_prep.h"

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

} // namespace

int main() {
    using namespace service;
    std::printf("Before power-off\n\n  is the hotspot's interface still up\n");

    char tmpl[] = "/tmp/p4wnp1-net-XXXXXX";
    const std::string root = mkdtemp(tmpl);
    mkdir((root + "/wlan0").c_str(), 0755);

    check(std::string(kHotspotInterface) == "uap0", "the interface checked is share-hotspot's AP_IF, uap0");
    check(!interface_present(kHotspotInterface, root), "no uap0: nothing to stop first");
    check(interface_present("wlan0", root), "...while other interfaces are seen");

    mkdir((root + "/uap0").c_str(), 0755);
    check(interface_present(kHotspotInterface, root), "uap0 up: the hotspot must be stopped first");

    rmdir((root + "/uap0").c_str());
    check(!interface_present(kHotspotInterface, root), "uap0 deleted by down(): clear to power off");

    check(!interface_present("", root) && !interface_present(nullptr, root),
          "an empty name is never present");
    check(!interface_present(kHotspotInterface, root + "/missing"), "no sysfs at all: not present");

    std::system(("rm -rf '" + root + "'").c_str());
    std::printf("\n%s\n", failures == 0 ? "ALL POWER PREP CHECKS PASS" : "POWER PREP FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
