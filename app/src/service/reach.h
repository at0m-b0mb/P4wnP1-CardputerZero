/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * How another device reaches this one: the web console's address and whether
 * the sharing hotspot is up. Shared by the first-run walkthrough and the
 * Network page's join card, so the two cannot disagree.
 */

#pragma once

#include <string>

namespace service {

// What a phone that joined the sharing hotspot opens. share-hotspot puts
// 172.24.0.1 on uap0 beside its own 192.168.44.1 (P4WNP1_CONSOLE_ADDR), so the
// address every P4wnP1 guide gives is the one shown. 192.168.44.1:8000 works
// too; it is the fallback the hotspot card mentions.
inline constexpr const char* kHotspotConsole = "172.24.0.1:8000";
inline constexpr const char* kHotspotGateway = "192.168.44.1:8000";

// The console address on the owner's own network: wlan0's IPv4 first, then
// any other non-loopback IPv4, as "a.b.c.d:8000". "" when the device has no
// address at all. `on_wifi`, when given, says whether it is wlan0's.
std::string lan_console_address(bool* on_wifi = nullptr);

// The IPv4 address the kernel has on `ifname` right now, "" if none. The
// engine's interface settings hold what it would configure (172.24.0.1 for
// wlan0, its own access point), which on the CardputerZero is never applied:
// the Status page printed that as the Wi-Fi address while wlan0 was on the
// owner's network at 10.0.0.x.
std::string live_ipv4(const char* ifname);

struct SharingHotspot {
    bool known = false;  // the engine's helper answered
    bool active = false;
    // The owner's "Share internet" setting (System page). false = local only:
    // the hotspot, its DHCP and the console work, nothing reaches the
    // internet. An engine older than the setting prints no `sharing=` line and
    // always shares, so the default is true.
    bool sharing = true;
};

// Asks the engine's share-hotspot helper (`status`, unprivileged). known is
// false when the engine is not installed.
SharingHotspot read_sharing_hotspot();

// `<helper> status 2>/dev/null`, ready for popen. The helper is the engine's
// /usr/lib/p4wnp1-aloa/share-hotspot; P4WNP1_SHARE_HOTSPOT replaces it for
// the simulator's screenshots, and only with a plain absolute path, since the
// string goes through a shell. Either way it runs as the panel's own user.
std::string share_hotspot_status_cmd();

// The console address to show for the hotspot. Sharing: 172.24.0.1:8000, the
// address every P4wnP1 guide gives. Local only: 192.168.44.1:8000. A phone
// that finds no internet on a Wi-Fi network sends everything that is not on
// that network's own subnet over mobile data instead (Android and iOS both
// do); 172.24.0.1 is a /32 reached THROUGH the gateway, so it would go to the
// carrier, while 192.168.44.1 is on the hotspot's own subnet and always stays
// on Wi-Fi.
inline const char* hotspot_console(const SharingHotspot& hs) {
    return hs.sharing ? kHotspotConsole : kHotspotGateway;
}

} // namespace service
