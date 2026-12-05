/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Bluetooth controller info and stored BT configurations.
 *
 * Shows whether the radio is available, its current state (powered,
 * discoverable, BLE, NAP), and the list of stored BT configs. The
 * operator can deploy or delete a stored config. Creating new configs
 * is the web console's job; this page is for switching on the go.
 */

#pragma once

#include "base_screen.h"

namespace screen {

enum class BluetoothAction {
    None,
    Deploy,
    Delete,
};

void arm_bluetooth_action(viewmodel::BaseViewModel& view_model, BluetoothAction action);
void confirm_bluetooth_action(viewmodel::BaseViewModel& view_model);

int bluetooth_stored_count();

class BluetoothScreen : public BaseScreen {
public:
    BluetoothScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~BluetoothScreen() override;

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
