/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "base_screen.h"

namespace screen {

// How many Wi-Fi template rows fit the content area at once when the AP is
// not active. When AP IS active the list is replaced by the QR + creds, so
// row-visible is irrelevant there.
constexpr int kNetworkRowsVisible = 4;

// Called by app.cpp when Enter is pressed on this page: arm the confirm band
// for applying the Wi-Fi template under the cursor. A second press (Y)
// commits.
void arm_network_apply(viewmodel::BaseViewModel& view_model);

// Called by app.cpp on Y press after a confirmation is armed: call
// DeployStoredWifiSettings for the cursor's row.
void confirm_network_apply(viewmodel::BaseViewModel& view_model);

// How many templates the last listing found, so the key handler knows how
// far the cursor may travel.
int wifi_template_count();

// True when the radio is currently acting as an AP, so the key handler
// knows the content is the QR view (and Enter reapplies the LAST applied
// template to disarm -- see the .cpp).
bool network_ap_active();

class NetworkScreen : public BaseScreen {
public:
    NetworkScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~NetworkScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();
    void poll();

    static void state_changed(lv_observer_t* observer, lv_subject_t* subject);
    static void poll_timer_cb(lv_timer_t* timer);

    lv_obj_t* content_{nullptr};
    lv_timer_t* poll_timer_{nullptr};
};

} // namespace screen
