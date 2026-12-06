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

enum class NetworkAction { Apply = 0, Delete, };
enum class NetworkView { WiFi = 0, Ethernet, };

void arm_network_apply(viewmodel::BaseViewModel& view_model);
void arm_network_delete(viewmodel::BaseViewModel& view_model);
void confirm_network_apply(viewmodel::BaseViewModel& view_model);
void confirm_network_delete(viewmodel::BaseViewModel& view_model);

void arm_ethernet_apply(viewmodel::BaseViewModel& view_model);
void arm_ethernet_delete(viewmodel::BaseViewModel& view_model);
void confirm_ethernet_apply(viewmodel::BaseViewModel& view_model);
void confirm_ethernet_delete(viewmodel::BaseViewModel& view_model);

NetworkAction network_action();
NetworkView network_view();
void toggle_network_view(viewmodel::BaseViewModel& view_model);

int wifi_template_count();
int ethernet_stored_count();
bool network_ap_active();

// The "Join this device" card: QR, Wi-Fi name, password, console address.
// Q opens and closes it; while open, the page's other keys do nothing.
bool network_join_card_open();
void toggle_network_join_card(viewmodel::BaseViewModel& view_model);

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
