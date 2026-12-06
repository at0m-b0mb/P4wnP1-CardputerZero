/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "../src/service/redact.h"

#include <cstdio>
#include <string>

namespace {
using namespace service;
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("    %-62s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) { ++failures; }
}
} // namespace

int main() {
    std::printf("Redaction\n\n  addresses\n");
    check(redact_ip("172.16.0.1") == "172.16.x.x", "the host part of an address is masked");
    check(redact_ip("192.168.1.44") == "192.168.x.x", "...on a home subnet too");
    check(redact_ip("10.0.0.1") == "10.0.x.x", "...and a ten-net");
    check(redact_ip("172.16.0.1").find("0.1") == std::string::npos,
          "...with no trace of the original host part");
    check(redact_ip("") == "", "an empty value is left alone");
    check(redact_ip("none") == "none", "the screen's own word for nothing is left alone");
    check(redact_ip("unknown") == "unknown", "...so is 'unknown'");
    check(redact_ip("172.16.0") == "172.16.0", "something that is not a dotted quad is untouched");
    check(redact_ip("1.2.3.4.5") == "1.2.3.4.5", "...five octets are not an address either");

    std::printf("\n  wi-fi\n");
    // Fixtures in the engine's own WiFiStateMode names (proto/grpc.proto).
    check(redact_wifi("AP_UP HomeNetwork") == "AP_UP <ssid>", "the SSID goes, the mode stays");
    check(redact_wifi("AP_UP HomeNetwork").find("Home") == std::string::npos,
          "...with no trace of the name");
    check(redact_wifi("STA_CONNECTED Home Net") == "STA_CONNECTED <ssid>",
          "an SSID with a space goes whole");
    check(redact_wifi("STA_NOT_CONNECTED") == "STA_NOT_CONNECTED",
          "a bare mode is not an SSID and is left alone");
    check(redact_wifi("AP_UP") == "AP_UP", "...nor is a bare AP_UP");
    check(redact_wifi("MyPrivateSSID") == "<ssid>", "a bare SSID is replaced wholesale");
    check(redact_wifi("Home Net") == "<ssid>", "...and one with a space leaks no first word");
    check(redact_wifi("idle") == "idle", "'idle' describes the radio, not a network");
    check(redact_wifi("unavailable") == "unavailable", "...so does 'unavailable'");
    check(redact_wifi("") == "", "...and empty stays empty");
    check(describe_wifi(redact_wifi("STA_NOT_CONNECTED")) == "client, not connected",
          "an unjoined radio still reads as unjoined once redacted");

    std::printf("\n  operator-chosen names\n");
    check(redact_name("my-office-rig", 0) == "item 1", "a loadout name is replaced");
    check(redact_name("exfil_to_mybox.js", 4) == "item 5", "...numbered so a list keeps its length");
    check(redact_name("", 0).empty(), "an empty name stays empty");

    std::printf("\n  the switch\n");
    {
        set_redaction(false);
        check(display_ip("172.16.0.1") == "172.16.0.1", "off by default: the real value is shown");
        check(display_wifi("AP_UP HomeNetwork") == "AP_UP HomeNetwork", "...and the real SSID");
        check(display_ssid("HomeNetwork") == "HomeNetwork" && display_secret("hunter22") == "hunter22",
              "...and the Network page's name and password");
        check(display_name("office-rig", 0) == "office-rig", "...and the real name");

        set_redaction(true);
        check(display_ip("172.16.0.1") == "172.16.x.x", "on: the address is masked");
        check(display_wifi("AP_UP HomeNetwork") == "AP_UP <ssid>", "...the SSID is masked");
        check(display_ssid("HomeNetwork") == "<ssid>", "...a bare SSID is masked");
        check(display_secret("hunter22") == "<password>", "...and so is the password");
        check(display_secret("").empty(), "...but an absent one stays absent");
        check(display_name("office-rig", 0) == "item 1", "...the name is masked");
        set_redaction(false);
    }

    std::printf("\n  wifi in words\n");
    check(describe_wifi("STA_CONNECTED Home") == "connected to Home", "a joined network reads as words");
    check(describe_wifi("STA_CONNECTED <ssid>") == "connected to <ssid>", "...a redacted SSID stays redacted");
    check(describe_wifi("STA_CONNECTED") == "connected", "...no SSID, no dangling 'to'");
    check(describe_wifi("STA_NOT_CONNECTED") == "client, not connected", "an unjoined client says so");
    check(describe_wifi("AP_UP P4wnP1") == "hotspot P4wnP1", "the hotspot is named");
    check(describe_wifi("idle") == "idle", "vocabulary passes through");
    check(describe_wifi("AP HomeNetwork") == "AP HomeNetwork", "an unknown mode passes through untouched");

    std::printf("\n%s\n", failures == 0 ? "ALL REDACTION CHECKS PASS" : "REDACTION FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
