/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * What has to be put away before the device is powered off or rebooted.
 *
 * Reported from the device (0.9.8): Shut down worked with the hotspot off and
 * hung with it on -- the device never powered off and needed a power cycle.
 * The engine powers off with a raw reboot(POWER_OFF), so no systemd stop jobs
 * run: the hotspot unit's ExecStop (`share-hotspot down`, which deletes the
 * uap0 access-point interface) never runs, and the kernel shuts the Wi-Fi
 * driver down with that second interface still up on the one brcmfmac radio
 * -- the firmware share-hotspot.sh already documents as wedging on vif churn.
 * An orderly `systemctl poweroff` would have stopped the unit first. The panel
 * now does that itself before it asks the engine.
 */

#pragma once

#include <string>

namespace service {

// share-hotspot's AP_IF.
constexpr const char* kHotspotInterface = "uap0";
constexpr const char* kNetRoot = "/sys/class/net";

// True while the named network interface exists.
bool interface_present(const char* name, const std::string& root = kNetRoot);

} // namespace service
