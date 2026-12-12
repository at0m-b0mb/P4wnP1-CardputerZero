/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "network_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "cable_screen.h"
#include "qr.h"
#include "reach.h"
#include "redact.h"
#include "input_activity.h"
#include "rpc_client.h"
#include "board.h"
#include "theme.h"
#include "token_source.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace screen {
namespace {

std::string api_base() {
    if (const char* v = dev_getenv("P4WNP1_API")) {
        return v;
    }
    return "http://127.0.0.1:8000";
}

std::string token_path() {
    return service::default_token_path();
}

// The Network page kept in anonymous-namespace globals rather than screen
// members so the arm/confirm functions app.cpp calls can reach it without
// reaching across a class pointer. Same pattern as every other sub-page.
service::RpcClient::WifiInfo g_info;
std::vector<std::string> g_templates;
bool g_listed_ok = false;      // did the shelf answer, as opposed to being empty
std::string g_message;
NetworkAction g_network_action = NetworkAction::Apply;
NetworkView g_network_view = NetworkView::WiFi;

std::vector<std::string> g_ethernet_configs;
bool g_ethernet_ok = false;


// http://172.24.0.1:8000 is where the engine serves its web UI when the AP
// is up (defaults.go:82-89 in upstream). Printed below the join info so the
// operator knows where to go once their phone has joined.
constexpr const char* kWebConsoleUrl = "http://172.24.0.1:8000";

// The WPA join payload and the QR widget now live in view::qr, shared with the
// first-run onboarding so the two cannot drift.

// The "Join this device" card (Q). The engine's own AP card below only ever
// appeared while the ENGINE's access point was up, which on the CardputerZero
// it never is -- the sharing hotspot carries the same name and key instead --
// so the join QR and the Wi-Fi password had become unreachable in the panel.
bool g_join_open = false;
service::SharingHotspot g_hotspot;

// "Turn AP off" applies the loadout the device boots with, read when the
// question is asked so the band can name it.
std::string g_ap_off_loadout;

// Set once this page has data worth drawing without a fetch.
bool g_loaded = false;

void refresh(service::RpcClient& client) {
    g_info = client.fetch_wifi_info();
    g_hotspot = service::read_sharing_hotspot();
    const service::Listing shelf = client.list_wifi_templates();
    g_listed_ok = shelf.ok;
    g_templates = shelf.items;

    const service::Listing eth = client.list_stored_ethernet_settings();
    g_ethernet_ok = eth.ok;
    g_ethernet_configs = eth.items;
}

const std::string& selected_name(viewmodel::BaseViewModel& view_model) {
    static const std::string none;
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor < 0 || cursor >= static_cast<int32_t>(g_templates.size())) {
        return none;
    }
    return g_templates[static_cast<std::size_t>(cursor)];
}

const std::string& ethernet_selected_name(viewmodel::BaseViewModel& view_model) {
    static const std::string none;
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor < 0 || cursor >= static_cast<int32_t>(g_ethernet_configs.size())) {
        return none;
    }
    return g_ethernet_configs[static_cast<std::size_t>(cursor)];
}

} // namespace

int wifi_template_count() {
    return static_cast<int>(g_templates.size());
}

bool network_ap_active() {
    return g_info.ap_active;
}

bool network_join_card_open() {
    return g_join_open;
}

void toggle_network_join_card(viewmodel::BaseViewModel& view_model) {
    if (view_model.deploy_state() != 0) {
        return; // a question is on screen; answer it first
    }
    g_join_open = !g_join_open;
    // Fresh hotspot state on open: it may have been toggled on the System page
    // a moment ago, and the card's first line is whether it is on.
    if (g_join_open) {
        g_hotspot = service::read_sharing_hotspot();
    }
    // Re-render through the cursor subject the screen observes. NOTIFY, not
    // set: lv_subject_set_int only notifies when the value changes, so
    // re-setting the same cursor drew nothing and Q looked dead.
    lv_subject_notify(view_model.gadget_cursor_subject());
}

NetworkAction network_action() {
    return g_network_action;
}

void arm_network_apply(viewmodel::BaseViewModel& view_model) {
    if (view_model.deploy_state() != 0) {
        return;
    }
    if (g_info.ap_active) {
        // The engine has no "stop AP" call, so turning it off means applying
        // the boot loadout. That used to be a loadout literally named
        // "startup", which most devices do not have, so the answer was an
        // engine error about a template nobody had mentioned. Use the one the
        // device is actually set to boot with, and say so when there is none.
        service::RpcClient client(api_base(), token_path());
        client.set_timeout_ms(1500);
        const service::Listing boot = client.startup_loadout();
        g_network_action = NetworkAction::Apply;
        if (!boot.ok || boot.items.empty()) {
            g_ap_off_loadout.clear();
            g_message = boot.ok ? "No boot loadout set, so nothing to return to."
                                : "Could not read the boot loadout.";
            view_model.set_deploy_state(4);
            return;
        }
        g_ap_off_loadout = boot.items.front();
        view_model.set_deploy_state(1);
        return;
    }
    if (!g_templates.empty()) {
        g_network_action = NetworkAction::Apply;
        view_model.set_deploy_state(1);
    }
}

void arm_network_delete(viewmodel::BaseViewModel& view_model) {
    if (!g_info.ap_active && !g_templates.empty()) {
        if (view_model.deploy_state() == 0) {
            g_network_action = NetworkAction::Delete;
            view_model.set_deploy_state(1);
        }
    }
}

void confirm_network_apply(viewmodel::BaseViewModel& view_model) {
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(6000);  // deploying a Wi-Fi config tears down the radio

    service::ActionOutcome out;
    std::string what;

    std::string custody_note;
    if (g_info.ap_active) {
        // Disarm: the engine has no "stop AP" RPC, so the boot loadout named
        // when the question was asked is applied -- all of it, USB included.
        if (g_ap_off_loadout.empty()) {
            g_message = "No boot loadout set, so nothing to return to.";
            view_model.set_deploy_state(4);
            return;
        }
        out = client.deploy_loadout(g_ap_off_loadout);
        what = g_ap_off_loadout;
        if (out.ok) {
            // A whole loadout can change the gadget; custody follows it.
            custody_note = reconcile_network_after_deploy(client).note;
        }
    }
    else {
        const std::string name = selected_name(view_model);
        if (name.empty()) {
            g_message = "Nothing selected.";
            view_model.set_deploy_state(4);
            return;
        }
        out = client.deploy_wifi_template(name);
        what = name;
    }

    if (out.ok) {
        // Re-read, don't assume. The engine's `mode` is the authority on
        // what the radio is now, and the user is about to see it.
        refresh(client);
        g_message = g_info.ap_active
                        ? "AP is up. SSID + QR on screen; join to see the web console."
                        : !custody_note.empty() ? custody_note
                                                : "Applied " + what + ".";
        view_model.set_deploy_state(3);
    }
    else {
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
}

void confirm_network_delete(viewmodel::BaseViewModel& view_model) {
    const std::string name = selected_name(view_model);
    if (name.empty()) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(2000);
    const service::ActionOutcome out = client.delete_wifi_template(name);

    if (out.ok) {
        g_templates.erase(
            std::remove(g_templates.begin(), g_templates.end(), name),
            g_templates.end());
        const int remaining = static_cast<int>(g_templates.size());
        if (view_model.gadget_cursor() >= remaining && remaining > 0) {
            view_model.set_gadget_cursor(remaining - 1);
        }
        g_message = "Deleted: " + name;
        view_model.set_deploy_state(3);
    }
    else {
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
    g_network_action = NetworkAction::Apply;
}

NetworkView network_view() {
    return g_network_view;
}

int ethernet_stored_count() {
    return static_cast<int>(g_ethernet_configs.size());
}

void toggle_network_view(viewmodel::BaseViewModel& view_model) {
    if (view_model.deploy_state() != 0) {
        view_model.set_deploy_state(0);
    }
    g_network_view = (g_network_view == NetworkView::WiFi)
                         ? NetworkView::Ethernet
                         : NetworkView::WiFi;
    view_model.set_gadget_cursor(0);
    g_network_action = NetworkAction::Apply;
}

void arm_ethernet_apply(viewmodel::BaseViewModel& view_model) {
    if (!g_ethernet_configs.empty() && view_model.deploy_state() == 0) {
        g_network_action = NetworkAction::Apply;
        view_model.set_deploy_state(1);
    }
}

void arm_ethernet_delete(viewmodel::BaseViewModel& view_model) {
    if (!g_ethernet_configs.empty() && view_model.deploy_state() == 0) {
        g_network_action = NetworkAction::Delete;
        view_model.set_deploy_state(1);
    }
}

void confirm_ethernet_apply(viewmodel::BaseViewModel& view_model) {
    const std::string name = ethernet_selected_name(view_model);
    if (name.empty()) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(4000);
    const service::ActionOutcome out = client.deploy_stored_ethernet_settings(name);

    if (out.ok) {
        g_message = "Applied: " + name;
        view_model.set_deploy_state(3);
    } else {
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
}

void confirm_ethernet_delete(viewmodel::BaseViewModel& view_model) {
    const std::string name = ethernet_selected_name(view_model);
    if (name.empty()) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(2000);
    const service::ActionOutcome out = client.delete_stored_ethernet_settings(name);

    if (out.ok) {
        g_ethernet_configs.erase(
            std::remove(g_ethernet_configs.begin(), g_ethernet_configs.end(), name),
            g_ethernet_configs.end());
        const int remaining = static_cast<int>(g_ethernet_configs.size());
        if (view_model.gadget_cursor() >= remaining && remaining > 0) {
            view_model.set_gadget_cursor(remaining - 1);
        }
        g_message = "Deleted: " + name;
        view_model.set_deploy_state(3);
    } else {
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
    g_network_action = NetworkAction::Apply;
}

NetworkScreen::NetworkScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

NetworkScreen::~NetworkScreen() {
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
}

void NetworkScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<NetworkScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void NetworkScreen::poll_timer_cb(lv_timer_t* timer) {
    // Not while the operator is still pressing: this call blocks the
    // thread that reads the keyboard (service/input_activity.h). The
    // timer keeps its period and comes round again.
    if (service::keys_recently_active()) {
        return;
    }
    auto* self = static_cast<NetworkScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void NetworkScreen::poll() {
    // Re-read only while nothing is armed or showing a result: polling in the
    // middle of a confirm would race with the operator's answer, and polling
    // while "Applied X" is on screen would wipe the success message after a
    // second.
    if (view_model().deploy_state() != 0) {
        return;
    }
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1200);
    refresh(client);
    render();
}

void NetworkScreen::build_content(lv_obj_t* content) {
    content_ = content;
    // The join card shows the Wi-Fi password and its QR. It is closed on
    // every visit: left open, it came back on screen the next time anyone
    // paged here, long after its owner had walked away.
    g_join_open = false;

    service::RpcClient client(api_base(), token_path());
    // Entering a page must not block on the engine. Tab rebuilds the screen,
    // and this fetch used to run while the key was still being handled. If
    // this page has been here before, draw last visit's data now and let the
    // poll timer refresh once the operator stops moving.
    if (!service::skip_entry_fetch(g_loaded)) {
        client.set_timeout_ms(1500);
        refresh(client);
        g_loaded = true;
    }

    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    // 3 seconds is slower than the Status screen (5s) because this one
    // listens for the operator pressing Enter to change state, and the
    // feedback loop should feel immediate.
    poll_timer_ = lv_timer_create(poll_timer_cb, 3000, this);

    render();
}

void NetworkScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const int32_t state = view_model().deploy_state();

    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    // --- the join card (Q): before "nothing answered", so Q always opens it --
    if (g_join_open) {
        const bool have_identity = g_info.ok && !g_info.ap_ssid.empty() && !g_info.ap_psk.empty();
        // + 8 px quiet zone = 92. 100 ran down into the note line: this
        // page has ~118 px between the title bar and the key hints.
        constexpr int kQrSize = 84;
        // Without a name and key there is no QR, so the text takes the width.
        const int x_text = have_identity ? metric::kGutter + kQrSize + 8 + 10 : metric::kGutter;
        const int text_w = kScreenWidth - x_text - metric::kGutter;

        if (have_identity) {
            // Built from the DISPLAYED values, so with P4WNP1_REDACT the code
            // carries the placeholders and not the real network.
            lv_obj_t* qr = view::make_qr(content_,
                                         view::wifi_qr_payload(service::display_ssid(g_info.ap_ssid),
                                                               service::display_secret(g_info.ap_psk)),
                                         kQrSize);
            lv_obj_align(qr, LV_ALIGN_TOP_LEFT, metric::kGutter, 4);
        }

        const bool on = g_hotspot.known && g_hotspot.active;
        int y = 4;
        {
            auto* head = lv_label_create(content_);
            lv_label_set_text(head, !g_hotspot.known ? "Hotspot unavailable"
                                    : on && !g_hotspot.sharing ? "Hotspot on, local only"
                                    : on            ? "Hotspot is on"
                                                    : "Hotspot is off");
            // The card's headline in the display serif.
            const lv_font_t* hf = view::board::type(assets()).figure;
            lv_obj_set_style_text_font(head, hf, 0);
            lv_obj_set_style_text_color(head, on ? p.success : p.warning, 0);
            lv_obj_align(head, LV_ALIGN_TOP_LEFT, x_text, y - 2);
            y += lv_font_get_line_height(hf) + 2;
        }
        // One line per fact, the key in a fixed column and the value beside
        // it: a key line over a value line needed 24 px a row and, at the
        // device font's line height, ran each value into the next key.
        const int key_w = 76;
        const auto row = [&](const char* k, const std::string& v, lv_color_t tone) {
            // The key a caption, the value in the mono: a password is read
            // character by character, and the mono keeps l, 1 and I apart.
            view::board::caption(content_, k, view::board::type(assets()), p, x_text, y + 3);

            // A value too wide for its column (a long password) takes the
            // whole line under its caption instead: a password is never cut.
            const lv_font_t* mono = view::board::type(assets()).mono;
            lv_point_t need{};
            lv_text_get_size(&need, v.c_str(), mono, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            int vx = x_text + key_w;
            int vw = text_w - key_w;
            if (need.x > vw) {
                y += lv_font_get_line_height(mono);
                vx = x_text;
                vw = text_w;
            }
            auto* val = lv_label_create(content_);
            lv_obj_set_style_text_font(val, mono, 0);
            lv_obj_set_style_text_color(val, tone, 0);
            lv_obj_set_width(val, vw);
            lv_obj_set_height(val, lv_font_get_line_height(face(f_value)));
            lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
            lv_label_set_text(val, v.c_str());
            lv_obj_align(val, LV_ALIGN_TOP_LEFT, vx, y + 1);
            y += lv_font_get_line_height(face(f_value)) + 2;
        };
        if (have_identity) {
            row("Wi-Fi", view::displayable(service::display_ssid(g_info.ap_ssid), face(f_value)), p.text);
            row("Password", service::display_secret(g_info.ap_psk), p.brass);
        }
        else {
            // No "-" rows: say what is missing and where it is set.
            auto* why = lv_label_create(content_);
            lv_obj_set_width(why, text_w);
            lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_font(why, face(f_label), 0);
            lv_obj_set_style_text_color(why, p.text, 0);
            lv_label_set_text(why, g_info.ok
                                       ? "No hotspot name or password is set yet. Set them in the web console."
                                       : "The engine is not answering, so the hotspot name and password are unknown.");
            lv_obj_align(why, LV_ALIGN_TOP_LEFT, x_text, y);
            lv_obj_update_layout(why);
            y += lv_obj_get_height(why) + 4;
        }
        // This card is the hotspot's, so its address is always the one a
        // phone on the hotspot opens. It used to switch to the home-network
        // address while the hotspot was off, and the owner could not tell
        // which network a given address belonged to; that one is in the note.
        // Local only shows 192.168.44.1, which a phone keeps on Wi-Fi when that
        // Wi-Fi has no internet (see service::hotspot_console).
        row("Then open", service::hotspot_console(g_hotspot), p.text);

        auto* note = lv_label_create(content_);
        const lv_font_t* nf = face(f_note);
        lv_obj_set_style_text_font(note, nf, 0);
        lv_obj_set_style_text_color(note, p.text_disabled, 0);
        lv_obj_set_width(note, kScreenWidth - (metric::kGutter * 2));
        lv_obj_set_height(note, lv_font_get_line_height(nf));
        lv_label_set_long_mode(note, LV_LABEL_LONG_DOT);
        bool on_wifi = false;
        const std::string lan = service::lan_console_address(&on_wifi);
        std::string note_text;
        if (on && !g_hotspot.sharing) {
            note_text = "No internet: local only.  System > Share internet.";
        }
        else if (on) {
            note_text = "Scan to join.  The password is on show.";
        }
        else if (g_hotspot.known && !g_hotspot.sharing) {
            note_text = "Off: System > Hotspot.  No internet: local only.";
        }
        else if (on_wifi) {
            note_text = "Off: System > Hotspot.  On your Wi-Fi: " + lan;
        }
        else {
            note_text = "Off: turn it on in System > Hotspot.  Q/Esc closes.";
        }
        lv_label_set_text(note, note_text.c_str());
        lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, metric::kGutter, -2);
        return;
    }

    // --- nothing answered -------------------------------------------------
    if (!g_info.ok) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, "No service");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 6);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why,
                          "The P4wnP1 service did not answer, so what the radio is doing is unknown.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 25);
        goto draw_band;
    }

    // ----- Ethernet view: stored interface configurations ------------------
    if (g_network_view == NetworkView::Ethernet) {
        {
            view::board::caption(content_, "Ethernet interfaces", view::board::type(assets()), p,
                                 metric::kGutter, 4);

            if (g_ethernet_ok && !g_ethernet_configs.empty()) {
                char s[40];
                std::snprintf(s, sizeof(s), "%d stored", static_cast<int>(g_ethernet_configs.size()));
                auto* cnt = lv_label_create(content_);
                lv_label_set_text(cnt, s);
                lv_obj_set_style_text_font(cnt, face(f_note), 0);
                lv_obj_set_style_text_color(cnt, p.text_disabled, 0);
                lv_obj_align(cnt, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 4);
            }
        }

        {
            auto* rule = lv_obj_create(content_);
            lv_obj_remove_style_all(rule);
            lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
            lv_obj_set_style_bg_color(rule, p.border, 0);
            lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
            lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 19);
        }

        if (g_ethernet_configs.empty()) {
            auto* none = lv_label_create(content_);
            lv_label_set_text(none, g_ethernet_ok ? "No Ethernet setups saved" : "Could not read the saved list");
            lv_obj_set_style_text_font(none, face(f_value), 0);
            lv_obj_set_style_text_color(none, g_ethernet_ok ? p.text_secondary : p.error, 0);
            lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 24);
        } else {
            const int32_t cursor = view_model().gadget_cursor();
            const int count = static_cast<int>(g_ethernet_configs.size());
            const int visible = list_rows_that_fit(state != 0);
            const int first = list_first_row(cursor, count, visible);
            for (int row = 0; row < visible && first + row < count; ++row) {
                const int index = first + row;
                const bool here = index == cursor;
                const int y = kListTop + row * kListPitch;

                if (here) {
                    make_selection_band(content_, metric::kGutter - 3, y,
                                        kScreenWidth - (metric::kGutter * 2) + 6,
                                        face(f_value), p.brass);
                }

                auto* label = lv_label_create(content_);
                lv_label_set_text(label, g_ethernet_configs[static_cast<std::size_t>(index)].c_str());
                lv_obj_set_style_text_font(label, here ? face(f_value) : face(f_label), 0);
                lv_obj_set_style_text_color(label, here ? p.text : p.text_secondary, 0);
                lv_obj_set_width(label, kScreenWidth - (metric::kGutter * 2));
                lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
                lv_obj_align(label, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
            }
        }

        // The band draws the same confirm/result for Ethernet as for WiFi:
        // the g_message and g_network_action are shared.
        goto draw_band;
    }

    if (g_info.ap_active && !g_info.ap_ssid.empty() && !g_info.ap_psk.empty()) {
        // ----- AP mode: QR + creds + URL ---------------------------------
        //
        // The whole point of the AP mode is that a phone joins and opens the
        // web console. The QR carries the Wi-Fi join (WPA format, native
        // scanner support on both platforms); the text next to it is the
        // creds and the URL to visit once joined.
        const std::string payload = view::wifi_qr_payload(service::display_ssid(g_info.ap_ssid),
                                                          service::display_secret(g_info.ap_psk));
        // 84 + 8 quiet zone, the join card's size: 110 ran 12 px past the
        // content area and clipped the bottom finder pattern.
        constexpr int kQrSize = 84;
        lv_obj_t* qr = view::make_qr(content_, payload, kQrSize);
        lv_obj_align(qr, LV_ALIGN_TOP_LEFT, metric::kGutter, 4);

        // Right-side text column, the join card's rows and words.
        const int x_text = metric::kGutter + kQrSize + 8 + 10;
        const int text_w = kScreenWidth - x_text - metric::kGutter;
        int y = 4;
        {
            auto* mode = lv_label_create(content_);
            lv_label_set_text(mode, "Hotspot is on");
            const lv_font_t* hf = view::board::type(assets()).figure;
            lv_obj_set_style_text_font(mode, hf, 0);
            lv_obj_set_style_text_color(mode, p.success, 0);
            lv_obj_align(mode, LV_ALIGN_TOP_LEFT, x_text, y - 2);
            y += lv_font_get_line_height(hf) + 2;
        }
        const int key_w = 76;
        const auto creds_row = [&](const char* k, const std::string& v, lv_color_t tone) {
            // As on the join card: a caption, the value in the mono, and a
            // value too wide for its column on its own full line.
            view::board::caption(content_, k, view::board::type(assets()), p, x_text, y + 3);
            const lv_font_t* mono = view::board::type(assets()).mono;
            lv_point_t need{};
            lv_text_get_size(&need, v.c_str(), mono, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            int vx = x_text + key_w;
            int vw = text_w - key_w;
            if (need.x > vw) {
                y += lv_font_get_line_height(mono);
                vx = x_text;
                vw = text_w;
            }
            auto* val = lv_label_create(content_);
            lv_obj_set_style_text_font(val, mono, 0);
            lv_obj_set_style_text_color(val, tone, 0);
            lv_obj_set_width(val, vw);
            lv_obj_set_height(val, lv_font_get_line_height(mono));
            lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
            lv_label_set_text(val, v.c_str());
            lv_obj_align(val, LV_ALIGN_TOP_LEFT, vx, y + 1);
            y += lv_font_get_line_height(face(f_value)) + 2;
        };
        creds_row("Wi-Fi", view::displayable(service::display_ssid(g_info.ap_ssid), face(f_value)), p.text);
        creds_row("Password", service::display_secret(g_info.ap_psk), p.brass);
        // The engine's own AP serves the console on 172.24.0.1 (kWebConsoleUrl).
        creds_row("Then open", std::string(kWebConsoleUrl).substr(7), p.text);

        // Warning: anyone looking at the screen sees the password. Small
        // print, dim, because the operator who turned the AP on chose this.
        auto* note = lv_label_create(content_);
        lv_label_set_text(note, "Scan to join. The password is on show.");
        lv_obj_set_style_text_font(note, face(f_note), 0);
        lv_obj_set_style_text_color(note, p.text_secondary, 0);
        lv_obj_set_width(note, text_w);
        lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
        lv_obj_align(note, LV_ALIGN_TOP_LEFT, x_text, y + 4);
        if (state != 0) {
            lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);   // the band needs the room
        }

        goto draw_band;
    }

    // ----- STA / disconnected / unknown: current state + template shelf --
    {
        // Say what the radio is doing in words; the engine's enum names
        // ("STA_CONNECTED") are for the engine.
        const std::string& m = g_info.current_mode;
        char head[80];
        lv_color_t head_tone = p.text_secondary;
        if (m == "STA_CONNECTED" && !g_info.current_ssid.empty()) {
            std::snprintf(head, sizeof(head), "Connected to %s",
                          service::display_ssid(g_info.current_ssid).c_str());
            head_tone = p.success;
        }
        else if (m.rfind("STA", 0) == 0) {
            std::snprintf(head, sizeof(head), "Wi-Fi client, not connected");
            head_tone = p.warning;
        }
        else if (m.empty() || m == "UNKNOWN") {
            std::snprintf(head, sizeof(head), "Wi-Fi state unknown");
        }
        else if (m.rfind("AP", 0) == 0) {
            std::snprintf(head, sizeof(head), "Wi-Fi: hotspot is up");
            head_tone = p.success;
        }
        else {
            std::snprintf(head, sizeof(head), "Wi-Fi: %s", m.c_str());
        }

        // AP status pip next to the heading
        {
            // A piece in the state's colour (docs/UI.md, "the pieces").
            constexpr int kPipSz = 7;
            const int pip_vy = (lv_font_get_line_height(face(f_value)) - kPipSz) / 2;
            auto* pip = lv_obj_create(content_);
            lv_obj_remove_style_all(pip);
            lv_obj_set_size(pip, kPipSz, kPipSz);
            lv_obj_set_style_radius(pip, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(pip, head_tone, 0);
            lv_obj_set_style_bg_opa(pip, LV_OPA_COVER, 0);
            lv_obj_align(pip, LV_ALIGN_TOP_LEFT, metric::kGutter, 1 + pip_vy);
        }

        auto* mode = lv_label_create(content_);
        lv_label_set_text(mode, head);
        lv_obj_set_style_text_font(mode, face(f_value), 0);
        lv_obj_set_style_text_color(mode, head_tone, 0);
        lv_obj_set_width(mode, 220);
        lv_label_set_long_mode(mode, LV_LABEL_LONG_DOT);
        lv_obj_align(mode, LV_ALIGN_TOP_LEFT, metric::kGutter + 12, 1);

        if (g_listed_ok && !g_templates.empty()) {
            char s[40];
            std::snprintf(s, sizeof(s), "%d stored", static_cast<int>(g_templates.size()));
            auto* stored = lv_label_create(content_);
            lv_label_set_text(stored, s);
            lv_obj_set_style_text_font(stored, face(f_note), 0);
            lv_obj_set_style_text_color(stored, p.text_disabled, 0);
            lv_obj_align(stored, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 4);
        }
    }

    {
        auto* rule = lv_obj_create(content_);
        lv_obj_remove_style_all(rule);
        lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
        lv_obj_set_style_bg_color(rule, p.border, 0);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
        lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 19);
    }

    if (g_templates.empty()) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, g_listed_ok ? "No Wi-Fi setups saved" : "Could not read the saved list");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, g_listed_ok ? p.text_secondary : p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 24);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why,
                          g_listed_ok
                              ? "Save a Wi-Fi setup in the web console; it appears here."
                              : "The service did not answer, so what is stored is unknown.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 42);
    }
    else {
        const int32_t cursor = view_model().gadget_cursor();
        const int count = static_cast<int>(g_templates.size());
        const int visible = list_rows_that_fit(state != 0);
        const int first = list_first_row(cursor, count, visible);
        for (int row = 0; row < visible && first + row < count; ++row) {
            const int index = first + row;
            const bool here = index == cursor;
            const int y = kListTop + row * kListPitch;

            if (here) {
                make_selection_band(content_, metric::kGutter - 3, y,
                                    kScreenWidth - (metric::kGutter * 2) + 6,
                                    face(f_value), p.brass);
            }

            auto* label = lv_label_create(content_);
            lv_label_set_text(label, g_templates[static_cast<std::size_t>(index)].c_str());
            lv_obj_set_style_text_font(label, here ? face(f_value) : face(f_label), 0);
            lv_obj_set_style_text_color(label, here ? p.text : p.text_secondary, 0);
            lv_obj_set_width(label, kScreenWidth - (metric::kGutter * 2));
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_align(label, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
        }

        // What Enter does, and where the hotspot's QR comes from -- the list
        // alone does not say that picking an access-point setup is how a
        // phone gets onto the device. Only when the rows leave room for it.
        if (state == 0 && count <= list_rows_that_fit(false) - 2) {
            auto* note = lv_label_create(content_);
            lv_label_set_text(note, "Enter applies a setup. A hotspot setup shows a QR\n"
                                    "here so a phone can join and open the web console.");
            lv_obj_set_style_text_font(note, face(f_note), 0);
            lv_obj_set_style_text_color(note, p.text_disabled, 0);
            lv_obj_set_width(note, kScreenWidth - (metric::kGutter * 2));
            lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, metric::kGutter, -2);
        }
    }

draw_band:
    if (state == 0) {
        return;
    }

    const char* message = nullptr;
    const char* keys = "Y yes    N cancel";
    lv_color_t tone = p.text_disabled;
    std::string prompt;

    switch (state) {
        case 1: {
            if (g_network_view == NetworkView::Ethernet) {
                const std::string& name = ethernet_selected_name(view_model());
                if (g_network_action == NetworkAction::Delete) {
                    prompt = "Delete \"" + (name.empty() ? "selected" : name) + "\"?";
                    tone = p.warning;
                    keys = "Y delete    N cancel";
                } else {
                    prompt = "Apply " + (name.empty() ? "selected" : name) + "?";
                    tone = p.brass;
                }
            }
            else if (g_info.ap_active) {
                // Honest about the size of it: a loadout sets USB and the
                // rest, not just the radio.
                prompt = "AP off: apply boot loadout " + g_ap_off_loadout + " (USB too)?";
                tone = p.brass;
            }
            else if (g_network_action == NetworkAction::Delete) {
                const std::string& name = selected_name(view_model());
                prompt = "Delete \"" + (name.empty() ? "selected" : name) + "\"?";
                tone = p.warning;
                keys = "Y delete    N cancel";
            }
            else {
                const std::string& name = selected_name(view_model());
                prompt = "Apply " + (name.empty() ? "selected" : name) +
                         "? The radio will reconnect.";
                tone = p.brass;
            }
            message = prompt.c_str();
            break;
        }
        case 2: message = "Working..."; tone = p.text_secondary; break;
        case 3: message = g_message.c_str(); tone = p.success; break;
        case 4:
        default:
            message = g_message.empty() ? "It would not do that." : g_message.c_str();
            tone = p.error;
            break;
    }
    auto* band = view::board::band(content_, p, false);

    auto* text = lv_label_create(band);
    lv_label_set_text(text, message);
    lv_obj_set_style_text_font(text, face(f_note), 0);
    lv_obj_set_style_text_color(text, tone, 0);
    lv_obj_set_width(text, kScreenWidth - (metric::kGutter * 2));
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_obj_set_height(text, band_line_height(face(f_note)));
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

    if (state == 1) {
        view::board::key_hints(band, keys, view::board::type(assets()), p, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
