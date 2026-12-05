/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "network_screen.h"

#include "asset_manager.h"
#include "bindings.h"
#include "qr.h"
#include "rpc_client.h"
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
    if (const char* v = std::getenv("P4WNP1_API")) {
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

void refresh(service::RpcClient& client) {
    g_info = client.fetch_wifi_info();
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

NetworkAction network_action() {
    return g_network_action;
}

void arm_network_apply(viewmodel::BaseViewModel& view_model) {
    if (g_info.ap_active || !g_templates.empty()) {
        if (view_model.deploy_state() == 0) {
            g_network_action = NetworkAction::Apply;
            view_model.set_deploy_state(1);
        }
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

    if (g_info.ap_active) {
        // Disarm: the engine has no "stop AP" RPC; the operator's expected
        // return state is whatever "startup" prescribes.
        out = client.deploy_loadout("startup");
        what = "startup";
    }
    else {
        const std::string name = selected_name(view_model);
        if (name.empty()) {
            g_message = "nothing selected";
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
        g_message = "nothing selected";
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
        g_message = "nothing selected";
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
        g_message = "nothing selected";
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

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1500);
    refresh(client);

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
            auto* heading = lv_label_create(content_);
            lv_label_set_text(heading, "Ethernet interfaces");
            lv_obj_set_style_text_font(heading, face(f_label), 0);
            lv_obj_set_style_text_color(heading, p.text_secondary, 0);
            lv_obj_align(heading, LV_ALIGN_TOP_LEFT, metric::kGutter, 1);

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
            lv_label_set_text(none, g_ethernet_ok ? "No ethernet configs stored" : "shelf did not answer");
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
        const std::string payload = view::wifi_qr_payload(g_info.ap_ssid, g_info.ap_psk);
        constexpr int kQrSize = 110;
        lv_obj_t* qr = view::make_qr(content_, payload, kQrSize);
        lv_obj_align(qr, LV_ALIGN_TOP_LEFT, metric::kGutter, 4);

        // Right-side text column -------------------------------------------
        const int x_text = metric::kGutter + kQrSize + 12;
        int y = 4;

        {
            auto* mode = lv_label_create(content_);
            lv_label_set_text(mode, "AP is UP");
            lv_obj_set_style_text_font(mode, face(f_value), 0);
            lv_obj_set_style_text_color(mode, p.success, 0);
            lv_obj_align(mode, LV_ALIGN_TOP_LEFT, x_text, y);
            y += 16;
        }

        const auto creds_row = [&](const char* k, const std::string& v) {
            auto* key = lv_label_create(content_);
            lv_label_set_text(key, k);
            lv_obj_set_style_text_font(key, face(f_note), 0);
            lv_obj_set_style_text_color(key, p.text_secondary, 0);
            lv_obj_align(key, LV_ALIGN_TOP_LEFT, x_text, y);

            auto* val = lv_label_create(content_);
            lv_label_set_text(val, v.c_str());
            lv_obj_set_style_text_font(val, face(f_value), 0);
            lv_obj_set_style_text_color(val, p.text, 0);
            lv_obj_set_width(val, kScreenWidth - x_text - metric::kGutter);
            lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
            lv_obj_align(val, LV_ALIGN_TOP_LEFT, x_text, y + 11);
            y += 26;
        };

        creds_row("SSID",  g_info.ap_ssid);
        creds_row("Pass",  g_info.ap_psk);
        creds_row("Open",  kWebConsoleUrl);

        // Warning: anyone looking at the screen sees the password. Small
        // print, dim, because the operator who turned the AP on chose this.
        auto* note = lv_label_create(content_);
        lv_label_set_text(note, "anyone looking at this screen sees the password");
        lv_obj_set_style_text_font(note, face(f_note), 0);
        lv_obj_set_style_text_color(note, p.text_disabled, 0);
        lv_obj_set_width(note, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(note, LV_LABEL_LONG_DOT);
        lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, metric::kGutter,
                     state == 0 ? -2 : -36);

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
            std::snprintf(head, sizeof(head), "Connected to %s", g_info.current_ssid.c_str());
            head_tone = p.success;
        }
        else if (m.rfind("STA", 0) == 0) {
            std::snprintf(head, sizeof(head), "Wi-Fi client, not connected");
            head_tone = p.warning;
        }
        else if (m.empty() || m == "UNKNOWN") {
            std::snprintf(head, sizeof(head), "Wi-Fi state unknown");
        }
        else {
            std::snprintf(head, sizeof(head), "Wi-Fi: %s", m.c_str());
        }

        // AP status pip next to the heading
        {
            constexpr int kPipSz = 4;
            const int pip_vy = (lv_font_get_line_height(face(f_label)) - kPipSz) / 2;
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
        lv_obj_set_style_text_font(mode, face(f_label), 0);
        lv_obj_set_style_text_color(mode, head_tone, 0);
        lv_obj_set_width(mode, 190);
        lv_label_set_long_mode(mode, LV_LABEL_LONG_DOT);
        lv_obj_align(mode, LV_ALIGN_TOP_LEFT, metric::kGutter + 8, 1);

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
        lv_label_set_text(none, g_listed_ok ? "No Wi-Fi configs stored" : "shelf did not answer");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, g_listed_ok ? p.text_secondary : p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 24);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why,
                          g_listed_ok
                              ? "Save a Wi-Fi config from the web UI, then it appears here."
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
                prompt = "Turn AP off and go back to the startup Wi-Fi?";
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
    auto* band = lv_obj_create(content_);
    lv_obj_remove_style_all(band);
    lv_obj_set_size(band, kScreenWidth, kBandHeight);
    lv_obj_set_style_bg_color(band, p.surface, 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(band, p.border, 0);
    lv_obj_set_style_border_width(band, metric::kHairline, 0);
    lv_obj_set_style_border_side(band, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_pad_all(band, 0, 0);
    lv_obj_clear_flag(band, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(band, LV_ALIGN_BOTTOM_MID, 0, 0);

    auto* text = lv_label_create(band);
    lv_label_set_text(text, message);
    lv_obj_set_style_text_font(text, face(f_note), 0);
    lv_obj_set_style_text_color(text, tone, 0);
    lv_obj_set_width(text, kScreenWidth - (metric::kGutter * 2));
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_obj_set_height(text, band_line_height(face(f_note)));
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

    if (state == 1) {
        auto* k = lv_label_create(band);
        lv_label_set_text(k, keys);
        lv_obj_set_style_text_font(k, face(f_note), 0);
        lv_obj_set_style_text_color(k, p.text_secondary, 0);
        lv_obj_align(k, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
