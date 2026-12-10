/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "base_screen.h"
#include "cable_follow.h"

#include <cstddef>
#include <string>
#include <vector>

namespace service {
class RpcClient;
}

namespace screen {

// THE ENDPOINT BUDGET.
//
// The dwc2 controller exposes a small, fixed number of USB endpoints and each
// gadget function spends some of them. Compose more than the budget and the
// deploy is refused -- correctly -- with a message that names a number and not
// a thing to turn off. So this screen counts before the deploy rather than
// after, and shows which function is spending what.
//
// Costs mirror endpointCost in P4wnP1's oled/client.go, which in turn mirrors
// service/SubSysUSB.go. Two copies of a number that must agree is exactly the
// arrangement that silently stops agreeing, so this one names its source.
//
// kEndpointBudget is 7 on a Pi Zero W. The CardputerZero is a CM0 and that has
// not been confirmed on hardware, so the figure is shown as the budget the app
// is assuming rather than as a measured fact.
constexpr int kEndpointBudget = 7;

struct GadgetFunction {
    const char* key;    // the service's toggle key
    const char* label;  // what it is called on screen
    int cost;           // endpoints spent when enabled
    bool enabled;       // local selection, not yet deployed
};

// How many rows the keypad can travel over. The nav bar needs the same number,
// so it is defined once here.
constexpr int kGadgetRows = 6;

enum class CableAction {
    Compose = 0,
    Preset,
};

// Deploy the current selection. Blocking: configfs teardown and rebuild is
// not instant, and there is nothing useful to do while it happens.
void deploy_selected(viewmodel::BaseViewModel& view_model);

// Arm deploy of a stored USB preset. Cycles through available presets.
void arm_usb_preset(viewmodel::BaseViewModel& view_model);

// Carry out the preset deploy.
void confirm_usb_preset(viewmodel::BaseViewModel& view_model);

// How many stored USB presets the last listing found.
int usb_preset_count();

// Step through the preset list (+1 forward, -1 back), wrapping.
void cycle_usb_preset(int direction);

// Whether the selection exceeds the endpoint budget. Checked before the
// confirm is even offered, so the operator is stopped by the panel with a
// readable reason rather than by the service with an arithmetic one.
// True when the current selection includes a function that brings up usbeth,
// and so will pause NetworkManager on deploy.
bool selection_carries_network(const viewmodel::BaseViewModel& view_model);

bool selection_over_budget(const viewmodel::BaseViewModel& view_model);

CableAction cable_action();

// Back to composing: a plain Enter deploys the toggles. Called on N, Esc and
// before Enter arms, so a cancelled preset question cannot come back as the
// answer to a later deploy.
void reset_cable_action();

// After ANY deploy that can change the USB gadget -- the Cable page's own, a
// USB preset, a loadout, a DB restore, the Network page's AP-off loadout --
// re-read the deployed functions and borrow or hand back NetworkManager to
// match. Only the Cable page's own deploy used to, so a loadout that brought
// up RNDIS left NetworkManager fighting it, and one that dropped it left
// NetworkManager stopped.
struct AfterDeploy {
    bool read = false;                // the gadget could be read back
    std::vector<std::string> on;      // its use_* keys, when read
    std::string note;                 // the line to show; "" when nothing to say
};
AfterDeploy reconcile_network_after_deploy(service::RpcClient& client);

// Step the mass-storage disk on: each image in turn, then an empty drive.
void cycle_disk();

// How many images the last listing found.
int disk_count();

// How often an open Cable page asks the service what is on the cable. A
// deploy from the web console (or a loadout, or the CLI) used to reach this
// page only when it was next entered: an owner who deployed from the console
// with the device showing Cable saw the old toggles until they left and came
// back. The USB link is read every service::kUsbLinkPollMs, as on Status.
constexpr int kCablePollMs = 1500;


class CableScreen : public BaseScreen {
public:
    CableScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~CableScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();
    void poll();
    void refresh_link();

    static void state_changed(lv_observer_t* observer, lv_subject_t* subject);
    static void poll_timer_cb(lv_timer_t* timer);
    static void link_timer_cb(lv_timer_t* timer);

    lv_obj_t* content_{nullptr};
    lv_timer_t* poll_timer_{nullptr};
    lv_timer_t* link_timer_{nullptr};
    int32_t deployed_mask_{-1};  // what the service last said is on the cable
    int shown_link_{-1};         // service::UsbLink last drawn
};

} // namespace screen
