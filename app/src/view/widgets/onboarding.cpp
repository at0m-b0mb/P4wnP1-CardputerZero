/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "onboarding.h"

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "qr.h"
#include "rpc_client.h"
#include "theme.h"
#include "token_source.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace view::widgets {
namespace {

constexpr int kStepCount = 4;
constexpr const char* kWebConsoleUrl = "172.24.0.1:8000";

// One line per page, the layout map shown on the "pages" step.
struct PageLine {
    const char* name;
    const char* purpose;
};
constexpr PageLine kPages[] = {
    {"Status",   "the dashboard"},
    {"Cable",    "compose the USB gadget"},
    {"Payloads", "run a script"},
    {"Loadouts", "saved bundles"},
    {"Jobs",     "what is running now"},
    {"System",   "device + identify"},
    {"Network",  "Wi-Fi + join QR"},
};

std::string api_base() {
    if (const char* v = std::getenv("P4WNP1_API")) {
        return v;
    }
    return "http://127.0.0.1:8000";
}

} // namespace

Onboarding::Onboarding(lv_obj_t* parent,
                       viewmodel::BaseViewModel& view_model,
                       app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

void Onboarding::set_on_finish(FinishFn on_finish) {
    on_finish_ = std::move(on_finish);
}

void Onboarding::build() {
    if (core_obj_ || !parent_) {
        return;
    }

    // Opaque-ish backdrop. Unlike the help popup it is NOT click-to-dismiss:
    // first-run setup is a sequence to move through, not a thing to tap away.
    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(core_obj_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(core_obj_, LV_OPA_70, 0);
    lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);

    panel_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(panel_);
    lv_obj_set_size(panel_, 300, 154);
    lv_obj_center(panel_);
    lv_obj_set_style_radius(panel_, 6, 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel_, 1, 0);
    lv_obj_set_style_shadow_width(panel_, 14, 0);
    lv_obj_set_style_shadow_opa(panel_, LV_OPA_20, 0);
    lv_obj_set_style_pad_all(panel_, 0, 0);
    lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel_, LV_OBJ_FLAG_CLICKABLE);

    title_ = lv_label_create(panel_);
    auto* title_font = assets_.load_standard_font(15);
    lv_obj_set_style_text_font(title_, title_font ? title_font : &lv_font_montserrat_14, 0);
    lv_obj_align(title_, LV_ALIGN_TOP_LEFT, 12, 9);

    badge_ = lv_label_create(panel_);
    auto* badge_font = assets_.load_standard_font(11);
    lv_obj_set_style_text_font(badge_, badge_font ? badge_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_radius(badge_, 3, 0);
    lv_obj_set_style_pad_hor(badge_, 6, 0);
    lv_obj_set_style_pad_ver(badge_, 2, 0);
    lv_obj_align(badge_, LV_ALIGN_TOP_RIGHT, -10, 7);

    body_ = lv_obj_create(panel_);
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, 276, 96);
    lv_obj_align(body_, LV_ALIGN_TOP_LEFT, 12, 32);
    lv_obj_set_style_pad_all(body_, 0, 0);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    footer_ = lv_label_create(panel_);
    lv_label_set_long_mode(footer_, LV_LABEL_LONG_CLIP);
    auto* footer_font = assets_.load_standard_font(10);
    lv_obj_set_style_text_font(footer_, footer_font ? footer_font : &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_align(footer_, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_size(footer_, LV_SIZE_CONTENT, 12);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_LEFT, 12, -7);

    lv_subject_add_observer_obj(view_model_.dark_mode_subject(), theme_observer_cb, core_obj_, this);
    apply_theme();
    hide();
}

void Onboarding::show() {
    if (!core_obj_) {
        build();
    }
    if (!core_obj_) {
        return;
    }
    step_ = 0;
    creds_ = service::read_firstrun_creds();
    render_step();
    lv_obj_move_foreground(core_obj_);
    lv_obj_remove_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void Onboarding::hide() {
    if (core_obj_ && lv_obj_is_valid(core_obj_)) {
        lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
    }
}

bool Onboarding::visible() const {
    return core_obj_ && lv_obj_is_valid(core_obj_) &&
           !lv_obj_has_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

bool Onboarding::handle_key(uint32_t key) {
    if (!visible()) {
        return false;
    }
    switch (key) {
        case LV_KEY_RIGHT:
        case LV_KEY_DOWN:
        case LV_KEY_ENTER:
            if (step_ < kStepCount - 1) {
                ++step_;
                render_step();
            }
            else {
                finish(true);
            }
            return true;
        case LV_KEY_LEFT:
        case LV_KEY_UP:
            if (step_ > 0) {
                --step_;
                render_step();
            }
            return true;
        case LV_KEY_ESC:
            finish(false);
            return true;
        default:
            // Swallow everything else while the walkthrough is up, so a stray
            // key cannot drive the screen behind it.
            return true;
    }
}

void Onboarding::finish(bool acknowledged) {
    hide();
    if (on_finish_) {
        on_finish_(acknowledged);
    }
}

void Onboarding::render_step() {
    if (!body_ || !lv_obj_is_valid(body_)) {
        return;
    }
    lv_obj_clean(body_);

    const auto p = view::palette(view_model_.is_dark_mode());
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };
    auto* f_body = assets_.load_standard_font(12, app::StandardFontWeight::Regular);
    auto* f_small = assets_.load_standard_font(11, app::StandardFontWeight::Regular);
    auto* f_value = assets_.load_standard_font(12, app::StandardFontWeight::Bold);

    char badge_text[16];
    std::snprintf(badge_text, sizeof(badge_text), "%d / %d", step_ + 1, kStepCount);
    lv_label_set_text(badge_, badge_text);

    const auto wrapped = [&](const char* text, const lv_font_t* font, lv_color_t colour, int y) {
        auto* l = lv_label_create(body_);
        lv_obj_set_width(l, 276);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, colour, 0);
        lv_label_set_text(l, text);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, y);
        return l;
    };

    // Place a following paragraph just under `above`, using its ACTUAL rendered
    // height rather than a hardcoded offset -- the standard font loaded on the
    // device has a taller line box than the desktop fallback, so a fixed y that
    // looked right in the sim overlapped the last wrapped line on real hardware.
    const auto stacked_y = [](lv_obj_t* above) -> int {
        lv_obj_update_layout(above);
        return lv_obj_get_y(above) + lv_obj_get_height(above) + 8;
    };

    switch (step_) {
        case 0: {
            lv_label_set_text(title_, "Welcome");
            auto* lead = wrapped(
                "P4wnP1 turns this device into a USB and network tool. "
                "This quick tour shows the screens, then gets you connected.",
                face(f_body), p.text, 0);
            wrapped("Tab switches pages, arrows move within one. Enter "
                    "selects, Esc goes back, H opens help.",
                    face(f_small), p.text_secondary, stacked_y(lead));
            lv_label_set_text(footer_, "Enter  Next >        Esc  Skip tour");
            break;
        }
        case 1: {
            lv_label_set_text(title_, "The pages");
            int y = 0;
            for (const auto& page : kPages) {
                auto* name = lv_label_create(body_);
                lv_obj_set_style_text_font(name, face(f_value), 0);
                lv_obj_set_style_text_color(name, p.brass, 0);
                lv_label_set_text(name, page.name);
                lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, y);

                auto* purpose = lv_label_create(body_);
                lv_obj_set_style_text_font(purpose, face(f_small), 0);
                lv_obj_set_style_text_color(purpose, p.text_secondary, 0);
                lv_label_set_text(purpose, page.purpose);
                lv_obj_align(purpose, LV_ALIGN_TOP_LEFT, 84, y);
                y += 13;
            }
            lv_label_set_text(footer_, "< Back     Enter  Next >     Esc  Skip");
            break;
        }
        case 2: {
            lv_label_set_text(title_, "Connect");

            // The engine's live AP config is the source of truth for what the
            // device actually broadcasts, so the QR always matches the real
            // hotspot. The one-time handoff is only a fallback for when the RPC
            // is unavailable (e.g. the token has not synced yet). Using the
            // handoff's own wifi_ssid here would advertise the per-device name
            // from initial.conf, which the engine does not broadcast.
            std::string ssid;
            std::string psk;
            {
                service::RpcClient client(api_base(), service::default_token_path());
                client.set_timeout_ms(1200);
                const service::RpcClient::WifiInfo wifi = client.fetch_wifi_info();
                if (wifi.ok && !wifi.ap_psk.empty()) {
                    ssid = wifi.ap_ssid;
                    psk = wifi.ap_psk;
                }
            }
            if (psk.empty()) {
                ssid = creds_.wifi_ssid;
                psk = creds_.wifi_psk;
            }

            const int text_x = 96;
            if (!ssid.empty() && !psk.empty()) {
                lv_obj_t* qr = view::make_qr(body_, view::wifi_qr_payload(ssid, psk), 88);
                lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 0, 0);
            }
            else {
                auto* none = lv_label_create(body_);
                lv_obj_set_style_text_font(none, face(f_small), 0);
                lv_obj_set_style_text_color(none, p.text_disabled, 0);
                lv_label_set_text(none, "Wi-Fi AP\nnot set");
                lv_obj_align(none, LV_ALIGN_TOP_LEFT, 0, 0);
            }

            int y = 0;
            const auto row = [&](const char* k, const std::string& v, lv_color_t vc) {
                auto* key = lv_label_create(body_);
                lv_obj_set_style_text_font(key, face(f_small), 0);
                lv_obj_set_style_text_color(key, p.text_secondary, 0);
                lv_label_set_text(key, k);
                lv_obj_align(key, LV_ALIGN_TOP_LEFT, text_x, y);
                y += 12;

                auto* val = lv_label_create(body_);
                lv_obj_set_width(val, 276 - text_x);
                lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
                lv_obj_set_style_text_font(val, face(f_value), 0);
                lv_obj_set_style_text_color(val, vc, 0);
                lv_label_set_text(val, v.c_str());
                lv_obj_align(val, LV_ALIGN_TOP_LEFT, text_x, y);
                y += 15;
            };

            const std::string admin_user = creds_.web_user.empty() ? "admin" : creds_.web_user;
            row("Admin user", admin_user, p.text);
            if (!creds_.web_pass.empty()) {
                row("Admin password", creds_.web_pass, p.brass);
            }
            else {
                row("Admin password", "see /root/INITIAL_CREDENTIALS.txt", p.text_disabled);
            }
            row("Web console", kWebConsoleUrl, p.text);
            lv_label_set_text(footer_, "< Back     Enter  Next >     Esc  Skip");
            break;
        }
        case 3:
        default: {
            lv_label_set_text(title_, "All set");
            if (!creds_.web_pass.empty()) {
                auto* lead = wrapped(
                    "Written the admin password down? It is shown only once. "
                    "Enter finishes setup and clears that one-time copy from "
                    "the device.",
                    face(f_body), p.text, 0);
                wrapped("The Wi-Fi key stays recoverable on the Network page; the "
                        "admin password does not.",
                        face(f_small), p.text_secondary, stacked_y(lead));
            }
            else {
                wrapped("You are ready to go. Press Enter to finish; open Help "
                        "with H on any page if you need it again.",
                        face(f_body), p.text, 0);
            }
            lv_label_set_text(footer_, "< Back        Enter  Finish");
            break;
        }
    }

    apply_theme();
}

void Onboarding::apply_theme() {
    if (!panel_) {
        return;
    }
    const auto colors = view::palette(view_model_.is_dark_mode());
    lv_obj_set_style_bg_color(panel_, colors.surface, 0);
    lv_obj_set_style_border_color(panel_, colors.border, 0);
    lv_obj_set_style_shadow_color(panel_, lv_color_black(), 0);
    lv_obj_set_style_text_color(title_, colors.text, 0);
    lv_obj_set_style_bg_color(badge_, colors.brass, 0);
    lv_obj_set_style_bg_opa(badge_, LV_OPA_20, 0);
    lv_obj_set_style_text_color(badge_, colors.brass, 0);
    lv_obj_set_style_text_color(footer_, colors.text_disabled, 0);
}

void Onboarding::theme_observer_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<Onboarding*>(lv_observer_get_user_data(observer));
    if (self && self->visible()) {
        self->render_step();
    }
    else if (self) {
        self->apply_theme();
    }
}

} // namespace view::widgets
