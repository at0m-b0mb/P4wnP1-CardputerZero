/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

namespace model {

enum class AppPage {
    Status   = 0,
    Cable    = 1,
    Payloads = 2,
    Loadouts = 3,
    Jobs     = 4,
    // The Wi-Fi network page, modelled on the upstream P4wnP1 web console's
    // Wi-Fi tab: a banner for the current radio state (mode, SSID, IP), a
    // list of stored Wi-Fi configurations (STA to home, AP hotspot, etc.),
    // and an Enter-confirm-apply flow for switching between them. When the
    // deployed config is AP, the SSID + PSK + a WPA QR code take over so a
    // phone joins with a scan rather than by typing a 20-character PSK on a
    // 46-key keyboard, then opens http://172.24.0.1:8000 for the full web
    // console.
    Network    = 5,
    // Bluetooth controller info and stored BT configs. The engine manages the
    // radio (powered, discoverable, NAP, BLE); the panel lists stored configs
    // and deploys or deletes them, same as it does for Wi-Fi.
    Bluetooth  = 6,
    // Settings come last, where every phone and laptop puts them: the page
    // you visit to change how the device behaves, not to use it. It was 6/8
    // in the middle of the tools, which the owner found unnatural.
    System     = 7,
};

// Pages in the order the page key walks them, and how many there are. Kept
// here so the navbar, the help popup and the screen manager cannot disagree
// about what exists.
constexpr int kAppPageCount = 8;

class BaseModel {
public:
    const char* app_title() const;
    const char* greeting() const;

    bool dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    AppPage current_page() const;
    void set_current_page(AppPage page);
    void toggle_page();

private:
    bool dark_mode_ = false;
    AppPage current_page_ = AppPage::Status;
};

} // namespace model
