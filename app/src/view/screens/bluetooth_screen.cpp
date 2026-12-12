/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "bluetooth_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "input_activity.h"
#include "rpc_client.h"
#include "token_source.h"
#include "board.h"
#include "theme.h"
#include "ui_const.h"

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

service::RpcClient::BluetoothInfo g_info;
std::vector<std::string> g_stored;
bool g_listed_ok = false;
std::string g_message;
BluetoothAction g_pending = BluetoothAction::None;

// Set once this page has data worth drawing without a fetch.
bool g_loaded = false;

void refresh(service::RpcClient& client) {
    g_info = client.fetch_bluetooth_info();
    const service::Listing shelf = client.list_bluetooth_stored();
    g_listed_ok = shelf.ok;
    g_stored = shelf.items;
}

// After the list changes (a delete, or a poll that finds it shorter): keep
// the cursor on a row that exists, so the next Enter or Del does not answer
// "nothing selected" against a list that plainly has rows.
void clamp_cursor(viewmodel::BaseViewModel& view_model) {
    const int32_t count = static_cast<int32_t>(g_stored.size());
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor >= count || cursor < 0) {
        view_model.set_gadget_cursor(count > 0 ? count - 1 : 0);
    }
}

const std::string& selected_name(viewmodel::BaseViewModel& view_model) {
    static const std::string none;
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor < 0 || cursor >= static_cast<int32_t>(g_stored.size())) {
        return none;
    }
    return g_stored[static_cast<std::size_t>(cursor)];
}

} // namespace

int bluetooth_stored_count() {
    return static_cast<int>(g_stored.size());
}

void arm_bluetooth_action(viewmodel::BaseViewModel& view_model, BluetoothAction action) {
    if (g_stored.empty() || view_model.deploy_state() != 0) {
        return;
    }
    g_pending = action;
    view_model.set_deploy_state(1);
}

void confirm_bluetooth_action(viewmodel::BaseViewModel& view_model) {
    const std::string name = selected_name(view_model);
    if (name.empty()) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(6000);

    service::ActionOutcome out;
    switch (g_pending) {
        case BluetoothAction::Deploy:
            out = client.deploy_bluetooth_stored(name);
            break;
        case BluetoothAction::Delete:
            out = client.delete_bluetooth_stored(name);
            if (out.ok) {
                refresh(client);
                clamp_cursor(view_model);
            }
            break;
        default:
            g_message = "nothing to do";
            view_model.set_deploy_state(4);
            return;
    }

    if (out.ok) {
        if (g_pending == BluetoothAction::Deploy) {
            refresh(client);
            clamp_cursor(view_model);
        }
        g_message = g_pending == BluetoothAction::Delete
                        ? "Deleted " + name + "."
                        : "Applied " + name + ".";
        view_model.set_deploy_state(3);
    } else {
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
}

BluetoothScreen::BluetoothScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

BluetoothScreen::~BluetoothScreen() {
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
}

void BluetoothScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<BluetoothScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void BluetoothScreen::poll_timer_cb(lv_timer_t* timer) {
    // Not while the operator is still pressing: this call blocks the
    // thread that reads the keyboard (service/input_activity.h). The
    // timer keeps its period and comes round again.
    if (service::keys_recently_active()) {
        return;
    }
    auto* self = static_cast<BluetoothScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void BluetoothScreen::poll() {
    if (view_model().deploy_state() != 0) {
        return;
    }
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1200);
    refresh(client);
    clamp_cursor(view_model());
    render();
}

void BluetoothScreen::build_content(lv_obj_t* content) {
    content_ = content;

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
    clamp_cursor(view_model());

    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    poll_timer_ = lv_timer_create(poll_timer_cb, 5000, this);

    render();
}

void BluetoothScreen::render() {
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

    // --- controller info banner -------------------------------------------
    if (!g_info.ok) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, "No service");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 6);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why,
                          "The P4wnP1 service did not answer, so the Bluetooth state is unknown.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 25);
        goto draw_band;
    }

    {
        // Line 1: availability + name
        const char* avail = g_info.available ? "Bluetooth ready" : "No Bluetooth";
        auto* status = lv_label_create(content_);
        lv_label_set_text(status, avail);
        lv_obj_set_style_text_font(status, face(f_value), 0);
        lv_obj_set_style_text_color(status, g_info.available ? p.success : p.error, 0);
        lv_obj_align(status, LV_ALIGN_TOP_LEFT, metric::kGutter, 1);

        if (!g_info.name.empty()) {
            auto* name = lv_label_create(content_);
            lv_label_set_text(name, g_info.name.c_str());
            // The adapter's name, quoted exactly: mono.
            lv_obj_set_style_text_font(name, view::board::type(assets()).mono, 0);
            lv_obj_set_style_text_color(name, p.text, 0);
            lv_obj_set_width(name, 160);
            lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
            // Flush right, like every other page's top-right value (a left-
            // aligned label in a 160 px box sat in the middle of the line).
            lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_align(name, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 1);
        }

        // Line 2: status flags as pip-dot + label pairs
        {
            // Each flag is a piece: solid when it holds, an empty ring when not.
            constexpr int kPipSz = 6;
            const int pip_vy = (lv_font_get_line_height(face(f_note)) - kPipSz) / 2;
            const int fy = 16;

            // Each label is MEASURED, not given a fixed width: the fixed 42 px
            // for "Hidden" was narrower than the face draws it, so the next
            // pip landed on the "n" and read as "Hidden• Classic".
            struct Flag { const char* label; bool active; };
            const Flag flags[] = {
                {g_info.powered      ? "On"      : "Off",     g_info.powered},
                {g_info.discoverable ? "Visible" : "Hidden",  g_info.discoverable},
                {g_info.low_energy   ? "BLE"     : "Classic", g_info.low_energy},
            };
            constexpr int kFlagGap = 10;
            int fx = metric::kGutter;
            for (const auto& f : flags) {
                auto* dot = lv_obj_create(content_);
                lv_obj_remove_style_all(dot);
                lv_obj_set_size(dot, kPipSz, kPipSz);
                lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_style_bg_color(dot, p.shine, 0);
                lv_obj_set_style_bg_opa(dot, f.active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
                if (!f.active) {
                    lv_obj_set_style_border_color(dot, p.text_disabled, 0);
                    lv_obj_set_style_border_width(dot, 1, 0);
                }
                lv_obj_align(dot, LV_ALIGN_TOP_LEFT, fx, fy + pip_vy);

                auto* fl = lv_label_create(content_);
                lv_label_set_text(fl, f.label);
                lv_obj_set_style_text_font(fl, face(f_note), 0);
                lv_obj_set_style_text_color(fl, f.active ? p.text_secondary
                                                         : p.text_disabled, 0);
                lv_obj_align(fl, LV_ALIGN_TOP_LEFT, fx + kPipSz + 3, fy);
                lv_point_t size{};
                lv_text_get_size(&size, f.label, face(f_note), 0, 0, LV_COORD_MAX,
                                 LV_TEXT_FLAG_NONE);
                fx += kPipSz + 3 + size.x + kFlagGap;
            }
            if (g_info.nap) {
                auto* dot = lv_obj_create(content_);
                lv_obj_remove_style_all(dot);
                lv_obj_set_size(dot, kPipSz, kPipSz);
                lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_style_bg_color(dot, p.shine, 0);
                lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
                lv_obj_align(dot, LV_ALIGN_TOP_LEFT, fx, fy + pip_vy);

                auto* fl = lv_label_create(content_);
                lv_label_set_text(fl, "NAP");
                lv_obj_set_style_text_font(fl, face(f_note), 0);
                lv_obj_set_style_text_color(fl, p.text_secondary, 0);
                lv_obj_align(fl, LV_ALIGN_TOP_LEFT, fx + kPipSz + 3, fy);
            }
        }
    }

    {
        auto* rule = lv_obj_create(content_);
        lv_obj_remove_style_all(rule);
        lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
        lv_obj_set_style_bg_color(rule, p.border, 0);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
        lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 28);
    }

    // --- stored configs list -----------------------------------------------
    if (g_stored.empty()) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, g_listed_ok ? "No Bluetooth setups saved" : "Could not read the saved list");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, g_listed_ok ? p.text_secondary : p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 32);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why,
                          g_listed_ok
                              ? "Save a Bluetooth setup in the web console; it appears here."
                              : "The service did not answer, so what is stored is unknown.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 48);
    } else {
        if (g_listed_ok) {
            char s[40];
            std::snprintf(s, sizeof(s), "%d stored", static_cast<int>(g_stored.size()));
            auto* stored = lv_label_create(content_);
            lv_label_set_text(stored, s);
            lv_obj_set_style_text_font(stored, face(f_note), 0);
            lv_obj_set_style_text_color(stored, p.text_disabled, 0);
            // On the flags line, right: at y=32 it sat inside the first
            // row's selection band.
            lv_obj_align(stored, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 15);
        }

        const int32_t cursor = view_model().gadget_cursor();
        const int count = static_cast<int>(g_stored.size());
        // The list starts below the banner+rule (y=32) rather than at kListTop
        const int list_top = 32;
        const int visible = (kContentHeight - list_top - (state != 0 ? kBandHeight : 0)) / kListPitch;
        const int first = list_first_row(cursor, count, visible);
        for (int row = 0; row < visible && first + row < count; ++row) {
            const int index = first + row;
            const bool here = index == cursor;
            const int y = list_top + row * kListPitch;

            if (here) {
                make_selection_band(content_, metric::kGutter - 3, y,
                                    kScreenWidth - (metric::kGutter * 2) + 6,
                                    face(f_value), p.brass);
            }

            auto* label = lv_label_create(content_);
            lv_label_set_text(label, g_stored[static_cast<std::size_t>(index)].c_str());
            lv_obj_set_style_text_font(label, here ? face(f_value) : face(f_label), 0);
            lv_obj_set_style_text_color(label, here ? p.text : p.text_secondary, 0);
            lv_obj_set_width(label, kScreenWidth - (metric::kGutter * 2));
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_align(label, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
        }

        if (state == 0 && count <= visible - 1) {
            auto* note = lv_label_create(content_);
            lv_label_set_text(note, "Enter deploys.  Del removes.");
            lv_obj_set_style_text_font(note, face(f_note), 0);
            lv_obj_set_style_text_color(note, p.text_disabled, 0);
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
            const std::string& name = selected_name(view_model());
            if (g_pending == BluetoothAction::Delete) {
                prompt = "Delete " + (name.empty() ? "selected" : name) + "?";
                tone = p.error;
            } else {
                prompt = "Deploy " + (name.empty() ? "selected" : name) + "?";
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
