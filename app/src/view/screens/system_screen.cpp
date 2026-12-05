/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "system_screen.h"

#include "asset_manager.h"
#include "bindings.h"
#include "rpc_client.h"
#include "token_source.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>


#ifndef P4WNP1_PANEL_VERSION
#define P4WNP1_PANEL_VERSION "unknown"
#endif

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

bool g_service_up = false;
bool g_checked = false;
std::string g_message;
SystemAction g_pending = SystemAction::Identify;

// True once a reboot or shutdown has been asked for. From that moment the
// screen stops reporting state: anything it drew would be about a device that
// is going away, and the panel has no way to tell "it worked" from "the
// connection dropped because it worked".
bool g_going_down = false;

struct RowSpec {
    const char* name;
    bool grave;  // true means the action is destructive / irreversible
};

const RowSpec kRows[kSystemActionRows] = {
    {"Identify",     false},
    {"DB Backup",    false},
    {"Auto-start",   false},
    {"Hotspot",      false},
    {"Boot default", false},
    {"DB Restore",   true},
    {"Reboot",       true},
    {"Shut down",    true},
};

constexpr int kGroupGap = 4;

bool g_autostart_known = false;
bool g_autostart_on    = false;

bool is_safe_username(const char* s) {
    if (!s || !*s) return false;
    for (const char* p = s; *p; ++p) {
        const char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
            continue;
        }
        return false;
    }
    return true;
}

bool is_safe_uid(const char* s) {
    if (!s || !*s) return false;
    for (const char* p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    return true;
}

std::string build_systemctl_cmd(const char* args) {
    const char* sudo_user = std::getenv("SUDO_USER");
    const char* sudo_uid  = std::getenv("SUDO_UID");
    if (sudo_user && sudo_user[0] && sudo_uid && sudo_uid[0] &&
        is_safe_username(sudo_user) && is_safe_uid(sudo_uid)) {
        std::string cmd = "XDG_RUNTIME_DIR=/run/user/";
        cmd += sudo_uid;
        cmd += " runuser -u ";
        cmd += sudo_user;
        cmd += " -- systemctl --user ";
        cmd += args;
        cmd += " >/dev/null 2>&1";
        return cmd;
    }
    std::string cmd = "systemctl --user ";
    cmd += args;
    cmd += " >/dev/null 2>&1";
    return cmd;
}

void probe_autostart() {
    std::string cmd = build_systemctl_cmd("is-enabled p4wnp1_panel-gate.timer");
    int rc = std::system(cmd.c_str());
    g_autostart_known = true;
    g_autostart_on = (rc == 0);  // 0 = enabled, non-zero = masked/disabled
}

bool g_hotspot_known = false;
bool g_hotspot_on    = false;

bool g_boot_default_known = false;
bool g_boot_default_on    = false;
std::string g_startup_loadout;

constexpr const char* kShareHotspot = "/usr/libexec/p4wnp1_panel/share-hotspot";
constexpr const char* kHotspotConf  = "/etc/p4wnp1_panel/sharehotspot.conf";
constexpr const char* kHotspotUnit  = "p4wnp1_panel-sharehotspot.service";

void probe_hotspot() {
    g_hotspot_known = false;
    g_hotspot_on = false;
    std::string status_cmd = std::string(kShareHotspot) + " status 2>/dev/null";
    FILE* pipe = popen(status_cmd.c_str(), "r");
    if (!pipe) return;
    char buf[256];
    while (std::fgets(buf, sizeof(buf), pipe)) {
        if (std::strncmp(buf, "active=", 7) == 0) {
            g_hotspot_known = true;
            g_hotspot_on = (std::strncmp(buf + 7, "yes", 3) == 0);
            break;
        }
    }
    pclose(pipe);
}

std::string hotspot_failure_reason() {
    FILE* pipe = popen("journalctl -t p4wnp1-sharehotspot -n 1 -o cat --since -60s 2>/dev/null", "r");
    std::string last;
    if (pipe) {
        char buf[256];
        while (std::fgets(buf, sizeof(buf), pipe)) last = buf;
        pclose(pipe);
    }
    if (last.find("another hostapd") != std::string::npos)
        return "Another AP already holds the radio.";
    if (last.find("not connected") != std::string::npos)
        return "Join a Wi-Fi network first. Nothing to share.";
    if (last.find("hostapd failed") != std::string::npos)
        return "The radio refused the hotspot.";
    return "Hotspot did not come up.";
}

bool is_safe_conf_value(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c == '\'' || c == '"' || c == '\\' || c == '$' || c == '`' ||
            c == '\n' || c == '\r' || c == 0) {
            return false;
        }
    }
    return true;
}

bool write_hotspot_conf(const std::string& ssid, const std::string& psk) {
    if (!is_safe_conf_value(ssid) || !is_safe_conf_value(psk)) return false;
    FILE* f = std::fopen(kHotspotConf, "w");
    if (!f) return false;
    std::fprintf(f, "SSID=\"%s\"\n", ssid.c_str());
    std::fprintf(f, "PSK=\"%s\"\n", psk.c_str());
    std::fprintf(f, "DNS_SERVERS=\"1.1.1.1,8.8.8.8\"\n");
    std::fprintf(f, "BACKSTOP_SECS=120\n");
    std::fclose(f);
    return true;
}

void probe_boot(service::RpcClient& client) {
    auto boot = client.startup_loadout();
    g_boot_default_known = boot.ok;
    g_boot_default_on = boot.ok && boot.items.empty();
    g_startup_loadout = boot.items.empty() ? std::string() : boot.items.front();
}

std::string g_backup_name;

} // namespace

void set_pending_system_action(SystemAction action) {
    g_pending = action;
}

void activate_system_row(viewmodel::BaseViewModel& view_model) {
    if (g_going_down || view_model.deploy_state() != 0) {
        return;
    }
    int32_t row = view_model.gadget_cursor();
    if (row < 0 || row >= kSystemActionRows) {
        row = 0;
    }
    g_pending = static_cast<SystemAction>(row);

    if (g_pending == SystemAction::Identify) {
        // The CardputerZero has no user LED, so blink the screen instead:
        // four quick white flashes the operator can see across a bench.
        for (int i = 0; i < 4; ++i) {
            lv_obj_set_style_bg_color(lv_screen_active(), lv_color_white(), 0);
            lv_refr_now(nullptr);
            lv_delay_ms(120);
            lv_obj_set_style_bg_color(lv_screen_active(),
                view::palette(view_model.is_dark_mode()).background, 0);
            lv_refr_now(nullptr);
            lv_delay_ms(120);
        }
        g_message = "That was this device.";
        view_model.set_deploy_state(3);
        return;
    }

    if (g_pending == SystemAction::DBBackup) {
        char name[32];
        std::time_t now = std::time(nullptr);
        std::strftime(name, sizeof(name), "panel_%Y%m%d_%H%M%S", std::localtime(&now));
        g_backup_name = name;

        service::RpcClient client(api_base(), token_path());
        client.set_timeout_ms(4000);
        const service::ActionOutcome out = client.db_backup(g_backup_name);
        g_message = out.ok ? "Backed up as " + g_backup_name + "."
                           : out.error;
        view_model.set_deploy_state(out.ok ? 3 : 4);
        return;
    }

    if (g_pending == SystemAction::AutoStart) {
        std::string cmd = g_autostart_on
            ? build_systemctl_cmd("mask p4wnp1_panel-gate.timer")
            : build_systemctl_cmd("unmask p4wnp1_panel-gate.timer");
        int rc = std::system(cmd.c_str());
        probe_autostart();
        g_message = (rc == 0)
            ? (g_autostart_on ? "Auto-start enabled." : "Auto-start disabled.")
            : "Could not change auto-start.";
        view_model.set_deploy_state(rc == 0 ? 3 : 4);
        return;
    }

    if (g_pending == SystemAction::Hotspot) {
        view_model.set_deploy_state(1);
        return;
    }

    if (g_pending == SystemAction::BootDefault) {
        service::RpcClient client(api_base(), token_path());
        client.set_timeout_ms(2000);
        service::ActionOutcome out;
        if (g_boot_default_on) {
            if (g_startup_loadout.empty()) {
                g_message = "No previous startup loadout to restore.";
                view_model.set_deploy_state(4);
                return;
            }
            out = client.set_startup_loadout(g_startup_loadout);
        } else {
            out = client.set_startup_loadout("");
        }
        probe_boot(client);
        g_message = out.ok
            ? (g_boot_default_on ? "Boots with defaults." : "Boots with " + g_startup_loadout + ".")
            : out.error;
        view_model.set_deploy_state(out.ok ? 3 : 4);
        return;
    }

    view_model.set_deploy_state(1);
}

void confirm_system_action(viewmodel::BaseViewModel& view_model) {
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(4000);

    if (g_pending == SystemAction::Hotspot) {
        if (g_hotspot_on) {
            std::string cmd = "systemctl stop ";
            cmd += kHotspotUnit;
            cmd += " >/dev/null 2>&1";
            std::system(cmd.c_str());
            probe_hotspot();
            // Stopping an inactive unit runs no ExecStop, so a hotspot brought up
            // outside the unit would survive; tear it down directly.
            if (g_hotspot_on) {
                std::string down = std::string(kShareHotspot) + " down >/dev/null 2>&1";
                std::system(down.c_str());
                probe_hotspot();
            }
            g_message = !g_hotspot_on ? "Hotspot turned off." : "Could not stop hotspot.";
            view_model.set_deploy_state(!g_hotspot_on ? 3 : 4);
        } else {
            client.set_timeout_ms(2000);
            auto wifi = client.fetch_wifi_info();
            if (!wifi.ok || wifi.ap_psk.size() < 8) {
                g_message = wifi.ok
                    ? "Engine AP passphrase too short. Set one in the web UI."
                    : "Could not read engine Wi-Fi settings.";
                view_model.set_deploy_state(4);
                return;
            }
            if (!write_hotspot_conf(wifi.ap_ssid, wifi.ap_psk)) {
                g_message = "Could not write hotspot config.";
                view_model.set_deploy_state(4);
                return;
            }
            std::string cmd = "systemctl start ";
            cmd += kHotspotUnit;
            cmd += " >/dev/null 2>&1";
            std::system(cmd.c_str());
            probe_hotspot();
            g_message = g_hotspot_on ? "Hotspot is up. Same name and key as the QR."
                                     : hotspot_failure_reason();
            view_model.set_deploy_state(g_hotspot_on ? 3 : 4);
        }
        return;
    }

    // DB operations return control to the screen.
    if (g_pending == SystemAction::DBBackup) {
        const service::ActionOutcome out = client.db_backup(g_backup_name);
        g_message = out.ok ? "Backed up as " + g_backup_name + "."
                           : out.error;
        view_model.set_deploy_state(out.ok ? 3 : 4);
        return;
    }
    if (g_pending == SystemAction::DBRestore) {
        // List backups, pick the most recent one. If none exist, fail.
        const service::Listing backups = client.list_db_backups();
        if (!backups.ok || backups.items.empty()) {
            g_message = backups.ok ? "No backups found." : "Could not list backups.";
            view_model.set_deploy_state(4);
            return;
        }
        const std::string& latest = backups.items.back();
        const service::ActionOutcome out = client.db_restore(latest);
        g_message = out.ok ? "Restored from " + latest + "."
                           : out.error;
        view_model.set_deploy_state(out.ok ? 3 : 4);
        return;
    }

    const bool rebooting = g_pending == SystemAction::Reboot;

    g_going_down = true;
    g_message = rebooting ? "Rebooting. This panel is going away with it."
                          : "Shutting down. Wait for the LED before unplugging.";
    view_model.set_deploy_state(3);
    lv_refr_now(nullptr);

    const service::ActionOutcome out = rebooting ? client.reboot() : client.shutdown();

    if (!out.ok) {
        g_going_down = false;
        g_message = out.error;
        view_model.set_deploy_state(4);
    }
}

SystemScreen::SystemScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

void SystemScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<SystemScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void SystemScreen::build_content(lv_obj_t* content) {
    content_ = content;

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1200);
    g_service_up = client.reachable();
    g_checked = true;
    probe_autostart();
    probe_hotspot();
    probe_boot(client);

    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    render();
}

void SystemScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const int32_t state = view_model().deploy_state();
    int32_t cursor = view_model().gadget_cursor();
    if (cursor < 0 || cursor >= kSystemActionRows) {
        cursor = 0;
    }

    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    // --- header: version + service verdict --------------------------------
    auto* caption = lv_label_create(content_);
    lv_label_set_text(caption, "P4wnP1 panel " P4WNP1_PANEL_VERSION);
    lv_obj_set_style_text_font(caption, face(f_label), 0);
    lv_obj_set_style_text_color(caption, p.text_secondary, 0);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, metric::kGutter, 1);

    {
        const char* verdict = !g_checked   ? "unchecked"
                            : g_service_up ? "service up"
                                           : "no service";
        auto* v = lv_label_create(content_);
        lv_label_set_text(v, verdict);
        lv_obj_set_style_text_font(v, face(f_note), 0);
        lv_obj_set_style_text_color(
            v, !g_checked ? p.text_disabled : (g_service_up ? p.success : p.error), 0);
        lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 4);
    }

    auto* rule = lv_obj_create(content_);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
    lv_obj_set_style_bg_color(rule, p.border, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 19);

    // --- action list, standard geometry with scrolling --------------------
    const int count = kSystemActionRows;
    const int visible = list_rows_that_fit(state != 0);
    const int first = list_first_row(cursor, count, visible);

    int gap = 0;
    for (int row = 0; row < visible && first + row < count; ++row) {
        const int index = first + row;
        const bool here = index == cursor;
        const bool grave = kRows[index].grave;

        if (grave && index > 0 && !kRows[index - 1].grave) {
            gap = kGroupGap;
        }
        const int y = kListTop + row * kListPitch + gap;

        if (here) {
            make_selection_band(content_, metric::kGutter - 3, y,
                                kScreenWidth - (metric::kGutter * 2) + 6,
                                face(f_value), p.brass);
        }

        auto* name = lv_label_create(content_);
        lv_label_set_text(name, kRows[index].name);
        lv_obj_set_style_text_font(name, here ? face(f_value) : face(f_label), 0);
        lv_obj_set_style_text_color(
            name, here ? (grave ? p.error : p.text) : p.text_secondary, 0);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter, y);

        // Toggle switches for the three boolean rows
        const auto draw_toggle = [&](int ty, bool on) {
            constexpr int kSwW = 18, kSwH = 9, kSwKnob = 5;
            const int sw_x = kScreenWidth - metric::kGutter - kSwW;
            const int sw_vy = (lv_font_get_line_height(face(f_label)) - kSwH) / 2;
            auto* sw_track = lv_obj_create(content_);
            lv_obj_remove_style_all(sw_track);
            lv_obj_set_size(sw_track, kSwW, kSwH);
            lv_obj_set_style_radius(sw_track, kSwH / 2, 0);
            lv_obj_align(sw_track, LV_ALIGN_TOP_LEFT, sw_x, ty + sw_vy);
            if (on) {
                lv_obj_set_style_bg_color(sw_track, p.brass, 0);
                lv_obj_set_style_bg_opa(sw_track, LV_OPA_COVER, 0);
            } else {
                lv_obj_set_style_border_color(sw_track, p.text_disabled, 0);
                lv_obj_set_style_border_width(sw_track, 1, 0);
                lv_obj_set_style_bg_opa(sw_track, LV_OPA_TRANSP, 0);
            }
            auto* sw_knob = lv_obj_create(content_);
            lv_obj_remove_style_all(sw_knob);
            lv_obj_set_size(sw_knob, kSwKnob, kSwKnob);
            lv_obj_set_style_radius(sw_knob, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(sw_knob, LV_OPA_COVER, 0);
            const int sw_ky = ty + sw_vy + (kSwH - kSwKnob) / 2;
            if (on) {
                lv_obj_set_style_bg_color(sw_knob, p.background, 0);
                lv_obj_align(sw_knob, LV_ALIGN_TOP_LEFT,
                             sw_x + kSwW - kSwKnob - 2, sw_ky);
            } else {
                lv_obj_set_style_bg_color(sw_knob, p.text_disabled, 0);
                lv_obj_align(sw_knob, LV_ALIGN_TOP_LEFT, sw_x + 2, sw_ky);
            }
        };

        if (index == static_cast<int>(SystemAction::AutoStart) && g_autostart_known)
            draw_toggle(y, g_autostart_on);
        if (index == static_cast<int>(SystemAction::Hotspot) && g_hotspot_known)
            draw_toggle(y, g_hotspot_on);
        if (index == static_cast<int>(SystemAction::BootDefault) && g_boot_default_known)
            draw_toggle(y, g_boot_default_on);
    }

    if (state == 0) {
        return;
    }

    // --- the band ----------------------------------------------------------
    const char* message = nullptr;
    lv_color_t tone = p.text_disabled;
    std::string prompt;
    switch (state) {
        case 1:
            switch (g_pending) {
                case SystemAction::Reboot:
                    prompt = "Reboot? The panel goes down with it.";
                    tone = p.error;
                    break;
                case SystemAction::Shutdown:
                    prompt = "Shut down? It will not come back by itself.";
                    tone = p.error;
                    break;
                case SystemAction::DBBackup:
                    prompt = "Back up as " + g_backup_name + "?";
                    tone = p.brass;
                    break;
                case SystemAction::DBRestore:
                    prompt = "Restore the most recent backup? This overwrites live data.";
                    tone = p.error;
                    break;
                case SystemAction::Hotspot:
                    prompt = g_hotspot_on
                        ? "Turn hotspot off? Anything joined to it drops off."
                        : "Turn hotspot on? A phone can join and open the web UI.";
                    tone = p.brass;
                    break;
                default:
                    prompt = "Confirm?";
                    tone = p.brass;
                    break;
            }
            message = prompt.c_str();
            break;
        case 2: message = "Asking..."; tone = p.text_secondary; break;
        case 3: message = g_message.c_str(); tone = g_going_down ? p.warning : p.success; break;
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
    // An explicit single-line height is what makes LONG_DOT actually clip.
    // Without it the label is content-sized, a long message wraps to a second
    // line, and that line prints straight through the key hints below -- which
    // is how "Apply airgap? ..." came out overlapping "Y yes  N cancel".
    lv_obj_set_height(text, band_line_height(face(f_note)));
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

    if (state == 1) {
        const char* hint = "Y yes    N cancel";
        switch (g_pending) {
            case SystemAction::Reboot:   hint = "Y reboot    N cancel";   break;
            case SystemAction::Shutdown: hint = "Y shut down    N cancel"; break;
            default: break;
        }
        auto* k = lv_label_create(band);
        lv_label_set_text(k, hint);
        lv_obj_set_style_text_font(k, face(f_note), 0);
        lv_obj_set_style_text_color(k, p.text_secondary, 0);
        lv_obj_align(k, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
