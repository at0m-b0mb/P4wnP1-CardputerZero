/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "system_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "backlight.h"
#include "power_prep.h"
#include "bindings.h"
#include "cable_screen.h"
#include "onboarding.h"
#include "reach.h"
#include "input_activity.h"
#include "rpc_client.h"
#include "token_source.h"
#include "board.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include <unistd.h>


#ifndef P4WNP1_PANEL_VERSION
#define P4WNP1_PANEL_VERSION "unknown"
#endif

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
    {"Back up data", false},
    {"Auto-start",   false},
    {"Hotspot",      false},
    {"Share internet", false},
    {"Boot default", false},
    {"Restore data", true},
    {"Reboot",       true},
    {"Shut down",    true},
    {"Uninstall P4wnP1", true},
};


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
// "Share internet". Known only when the engine's share-hotspot prints a
// `sharing=` line; an older engine has no such setting (and always shares).
bool g_sharing_known = false;
bool g_sharing_on    = true;

bool g_boot_default_known = false;
bool g_boot_default_on    = false;
std::string g_startup_loadout;
// The last NON-EMPTY startup loadout seen, kept apart from the live reading:
// turning "Boot default" on clears the setting, and the probe that follows
// used to overwrite the one name the toggle needed to turn it back off.
std::string g_last_startup_loadout;

// The hotspot is the ENGINE package's (p4wnp1-aloa): the store will not take a
// root unit in this one. The panel runs unprivileged, starts and stops the unit
// through a polkit rule the engine ships, and reads state from `status`, which
// needs no privilege.
//
// "Share internet" works the same way, with no new power: the engine ships two
// oneshot units with the choice baked into each (share-hotspot sharing on /
// off), and polkit lets the sudo group START them and nothing else. The panel
// picks one; it never writes a file root reads. The script records the choice
// in a root-owned flag and applies it to a running hotspot in place.
constexpr const char* kHotspotUnit   = "p4wnp1_panel-sharehotspot.service";
constexpr const char* kShareUnit     = "p4wnp1_panel-sharehotspot-share.service";
constexpr const char* kLocalOnlyUnit = "p4wnp1_panel-sharehotspot-localonly.service";

// "Uninstall P4wnP1": the engine ships a oneshot that purges both packages and
// every user's panel state (uninstall.sh). Same shape as the units above: the
// panel may START it and nothing else, and it takes no input. It asks twice,
// because it cannot be undone: the second Y is the one that runs it.
constexpr const char* kUninstallUnit = "p4wnp1_panel-uninstall.service";
bool g_uninstall_sure = false;

// After the start, the app has to notice the removal itself. It used to say
// "This app closes when it is done" and then stay open: prerm only stopped the
// copy auto-start had opened, never one opened from the launcher, so the panel
// sat on a deleted binary until someone held Esc.
//
// The watch: once a second, has our own program file been deleted
// (/proc/self/exe reads "... (deleted)")? That is dpkg removing the package,
// so quit the normal way, back to the launcher. If the uninstaller's run unit
// (uninstall.sh's UNIT) has ended and our file is still there, it gave up:
// say so and give the screen back. A hard limit covers a run that hangs.
constexpr const char* kUninstallRunUnit = "p4wnp1-uninstall-run.service";
constexpr uint32_t kUninstallGiveUpMs = 5u * 60u * 1000u;
lv_timer_t* g_uninstall_watch = nullptr;
uint32_t g_uninstall_started = 0;

bool own_binary_deleted() {
    char path[512];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) return false;   // not Linux (the simulator): never fires
    path[n] = '\0';
    static constexpr char kDeleted[] = " (deleted)";
    const size_t len = static_cast<size_t>(n);
    const size_t tail = sizeof(kDeleted) - 1;
    return len > tail && std::strcmp(path + len - tail, kDeleted) == 0;
}

// "active", "activating", "inactive", "failed"... A finished run unit is
// --collect'ed, so it reads "inactive" whether it worked or not.
std::string run_unit_state() {
    std::string out;
    const std::string cmd = std::string("systemctl is-active ") + kUninstallRunUnit + " 2>/dev/null";
    if (FILE* pipe = popen(cmd.c_str(), "r")) {
        char buf[64];
        if (std::fgets(buf, sizeof(buf), pipe)) out = buf;
        pclose(pipe);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

// --- after a reboot or shutdown has been asked for ---------------------------
// The engine usually takes the call without answering (it closes its servers
// as it goes down), so "it worked" is only ever known by the panel ceasing to
// exist. If this panel is still running this long after, it did not happen:
// the screen comes back and says so instead of sitting on a dark display or a
// message that is no longer true.
constexpr uint32_t kPowerGiveUpMs = 20000;
lv_timer_t* g_power_watch = nullptr;
int g_backlight_before = -1;  // what set_backlight() replaced, -1 for nothing

void stop_power_watch() {
    if (g_power_watch) {
        lv_timer_delete(g_power_watch);
        g_power_watch = nullptr;
    }
}

void power_watch_tick(lv_timer_t* timer) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_timer_get_user_data(timer));
    stop_power_watch();
    service::restore_backlight(g_backlight_before);
    g_backlight_before = -1;
    g_going_down = false;
    g_message = g_pending == SystemAction::Reboot
                    ? "Still running 20 s later: the reboot did not happen."
                    : "Still running 20 s later: the shutdown did not happen.";
    view_model->set_deploy_state(4);
}

void stop_uninstall_watch() {
    if (g_uninstall_watch) {
        lv_timer_delete(g_uninstall_watch);
        g_uninstall_watch = nullptr;
    }
}

void uninstall_watch_tick(lv_timer_t* timer) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_timer_get_user_data(timer));
    if (own_binary_deleted()) {
        stop_uninstall_watch();
        view_model->request_quit();
        return;
    }
    const uint32_t waited = lv_tick_elaps(g_uninstall_started);
    // Give the run unit a few seconds to appear before reading it as ended.
    const bool ended = waited >= 5000 && [] {
        const std::string s = run_unit_state();
        return s != "active" && s != "activating" && s != "reloading";
    }();
    if (ended || waited >= kUninstallGiveUpMs) {
        stop_uninstall_watch();
        g_going_down = false;
        g_uninstall_sure = false;
        g_message = "Uninstall did not finish. See /var/log/p4wnp1-uninstall.log";
        view_model->set_deploy_state(4);
    }
}

void probe_hotspot() {
    // The helper's `status`, unprivileged. A missing `sharing=` line (an
    // engine older than the setting) leaves that row without a toggle.
    g_hotspot_known = false;
    g_hotspot_on = false;
    g_sharing_known = false;
    g_sharing_on = true;
    const std::string status_cmd = service::share_hotspot_status_cmd();
    FILE* pipe = popen(status_cmd.c_str(), "r");
    if (!pipe) return;
    char buf[256];
    while (std::fgets(buf, sizeof(buf), pipe)) {
        if (std::strncmp(buf, "active=", 7) == 0) {
            g_hotspot_known = true;
            g_hotspot_on = (std::strncmp(buf + 7, "yes", 3) == 0);
        }
        else if (std::strncmp(buf, "sharing=", 8) == 0) {
            g_sharing_known = true;
            g_sharing_on = (std::strncmp(buf + 8, "no", 2) != 0);
        }
    }
    pclose(pipe);
}

// `systemctl <verb> <unit>`, never prompting; returns what it printed (empty
// on success), so a refusal can be told apart from a failure.
std::string hotspot_systemctl(const char* verb, const char* unit = kHotspotUnit) {
    std::string cmd = "systemctl --no-ask-password ";
    cmd += verb;
    cmd += " ";
    cmd += unit;
    cmd += " 2>&1";
    std::string out;
    if (FILE* pipe = popen(cmd.c_str(), "r")) {
        char buf[256];
        while (std::fgets(buf, sizeof(buf), pipe)) out += buf;
        pclose(pipe);
    }
    return out;
}

// Why the hotspot did not change, from systemctl's answer first (refused or
// missing) and then from the script's own last log line (it ran and gave up).
std::string hotspot_failure_reason(const std::string& systemctl_out) {
    if (systemctl_out.find("authentication required") != std::string::npos ||
        systemctl_out.find("Access denied") != std::string::npos)
        return "Not allowed. Update the P4wnP1 engine.";
    if (systemctl_out.find("not found") != std::string::npos)
        return "Hotspot needs the P4wnP1 engine package.";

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
    if (last.find("could not read the engine") != std::string::npos)
        return "The P4wnP1 engine is not answering.";
    if (last.find("shorter than 8") != std::string::npos)
        return "The hotspot password is too short. Set one in the web console.";
    if (last.find("hostapd failed") != std::string::npos)
        return "The radio refused the hotspot.";
    return "Hotspot did not come up.";
}

// Why "Share internet" did not change. The setting units are new in engine
// 0.9.1; on an older engine systemctl says the unit is not found.
std::string sharing_failure_reason(const std::string& systemctl_out) {
    if (systemctl_out.find("authentication required") != std::string::npos ||
        systemctl_out.find("Access denied") != std::string::npos ||
        systemctl_out.find("not found") != std::string::npos)
        return "Update the P4wnP1 engine for this.";
    return "Could not change sharing.";
}

void probe_boot(service::RpcClient& client) {
    auto boot = client.startup_loadout();
    g_boot_default_known = boot.ok;
    g_boot_default_on = boot.ok && boot.items.empty();
    g_startup_loadout = boot.items.empty() ? std::string() : boot.items.front();
    if (!g_startup_loadout.empty()) {
        g_last_startup_loadout = g_startup_loadout;
    }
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
    g_uninstall_sure = false;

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

    if (g_pending == SystemAction::Sharing) {
        probe_hotspot();
        if (!g_hotspot_known) {
            g_message = "Hotspot needs the P4wnP1 engine package.";
            view_model.set_deploy_state(4);
            return;
        }
        if (!g_sharing_known) {
            g_message = "Update the P4wnP1 engine for this.";
            view_model.set_deploy_state(4);
            return;
        }
        view_model.set_deploy_state(1);
        return;
    }

    if (g_pending == SystemAction::BootDefault) {
        service::RpcClient client(api_base(), token_path());
        client.set_timeout_ms(2000);
        service::ActionOutcome out;
        if (g_boot_default_on) {
            // Off again: back to the loadout that was set before.
            if (g_last_startup_loadout.empty()) {
                g_message = "No previous startup loadout to restore.";
                view_model.set_deploy_state(4);
                return;
            }
            out = client.set_startup_loadout(g_last_startup_loadout);
        } else {
            // On: clear the setting. set_startup_loadout("") was refused
            // locally as "nothing selected", so this row could never turn on.
            out = client.clear_startup_loadout();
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
            const std::string out = hotspot_systemctl("stop");
            probe_hotspot();
            g_message = !g_hotspot_on ? "Hotspot turned off." : hotspot_failure_reason(out);
            if (g_hotspot_on && g_message == "Hotspot did not come up.") {
                g_message = "Could not stop hotspot.";
            }
            view_model.set_deploy_state(!g_hotspot_on ? 3 : 4);
        } else {
            // The unit reads the AP name and key from the engine itself, as
            // root, so nothing here has to write them anywhere.
            const std::string out = hotspot_systemctl("start");
            probe_hotspot();
            g_message = !g_hotspot_on ? hotspot_failure_reason(out)
                      : g_sharing_on  ? "Hotspot is up. Same name and key as the QR."
                                      : "Hotspot is up. Local only, no internet.";
            view_model.set_deploy_state(g_hotspot_on ? 3 : 4);
            if (g_hotspot_on) {
                view::widgets::request_hotspot_card();
            }
        }
        return;
    }

    if (g_pending == SystemAction::Sharing) {
        const bool want = !g_sharing_on;
        const std::string out = hotspot_systemctl("start", want ? kShareUnit : kLocalOnlyUnit);
        probe_hotspot();
        const bool done = g_sharing_known && g_sharing_on == want;
        if (!done) {
            g_message = sharing_failure_reason(out);
        }
        else if (want) {
            g_message = g_hotspot_on ? "Sharing internet with the hotspot."
                                     : "The hotspot will share internet.";
        }
        else {
            g_message = g_hotspot_on ? "Local only now. The web console still works."
                                     : "The hotspot will be local only.";
        }
        view_model.set_deploy_state(done ? 3 : 4);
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
        if (out.ok) {
            // A restore can bring a different gadget with it; networking
            // custody follows whatever is on the cable afterwards.
            const AfterDeploy after = reconcile_network_after_deploy(client);
            if (!after.note.empty()) {
                g_message = after.note;
            }
        }
        view_model.set_deploy_state(out.ok ? 3 : 4);
        return;
    }

    if (g_pending == SystemAction::Uninstall) {
        if (!g_uninstall_sure) {
            g_uninstall_sure = true;        // the band now asks the last time
            view_model.set_deploy_state(1);
            return;
        }
        const std::string out = hotspot_systemctl("start", kUninstallUnit);
        if (!out.empty()) {
            g_uninstall_sure = false;
            g_message = (out.find("not found") != std::string::npos)
                ? "Update the P4wnP1 engine for this."
                : (out.find("authentication required") != std::string::npos ||
                   out.find("Access denied") != std::string::npos)
                ? "Not allowed. Update the P4wnP1 engine."
                : "Could not start the uninstall.";
            view_model.set_deploy_state(4);
            return;
        }
        g_going_down = true;
        g_message = "Removing P4wnP1. This app closes when it is done.";
        view_model.set_deploy_state(3);
        stop_uninstall_watch();
        g_uninstall_started = lv_tick_get();
        g_uninstall_watch = lv_timer_create(uninstall_watch_tick, 1000, &view_model);
        return;
    }

    // Only the two power actions reach here, named outright. An action that
    // fell through used to land on client.shutdown() -- the one call that
    // cannot be taken back.
    if (g_pending != SystemAction::Reboot && g_pending != SystemAction::Shutdown) {
        g_message = "Nothing to confirm.";
        view_model.set_deploy_state(4);
        return;
    }
    const bool rebooting = g_pending == SystemAction::Reboot;

    g_going_down = true;

    // The hotspot first. The engine powers off without systemd, so the
    // hotspot unit's own stop never runs and the kernel would shut the Wi-Fi
    // driver down with uap0 still up, which hung the device (power_prep.h).
    if (service::interface_present(service::kHotspotInterface)) {
        g_message = "Stopping the hotspot first...";
        view_model.set_deploy_state(3);
        lv_refr_now(nullptr);
        const std::string said = hotspot_systemctl("stop");
        for (int i = 0; i < 20 && service::interface_present(service::kHotspotInterface); ++i) {
            usleep(250 * 1000);  // down() deletes uap0 as its last radio step
        }
        probe_hotspot();
        if (service::interface_present(service::kHotspotInterface)) {
            // One line in the band, so short; systemctl's answer goes to the
            // log for whoever looks.
            g_going_down = false;
            if (!said.empty()) {
                std::fprintf(stderr, "[p4wnp1] hotspot stop before power-off: %s\n",
                             hotspot_failure_reason(said).c_str());
            }
            g_message = rebooting ? "The hotspot would not stop, so no reboot."
                                  : "The hotspot would not stop, so no shutdown.";
            view_model.set_deploy_state(4);
            return;
        }
    }

    g_message = rebooting ? "Rebooting. This panel is going away with it."
                          : "Shutting down. Wait for the LED before unplugging.";
    view_model.set_deploy_state(3);
    lv_refr_now(nullptr);

    // Dark BEFORE the call, as the CardputerZero's own launcher does: the
    // engine halts the CPU a quarter of a second after taking the call, and a
    // halted device otherwise keeps its last frame lit (service/backlight.h).
    stop_power_watch();
    g_backlight_before = rebooting ? -1 : service::set_backlight(0);

    const service::ActionOutcome out = rebooting ? client.reboot() : client.shutdown();

    if (!out.ok) {
        // Refused, or nothing listening: nothing is going down.
        service::restore_backlight(g_backlight_before);
        g_backlight_before = -1;
        g_going_down = false;
        g_message = out.error;
        view_model.set_deploy_state(4);
        return;
    }
    // Taken -- answered, or the line dropped as the engine went down (which
    // used to be shown as "no service: Empty reply from server" while the
    // device halted underneath it). Only the panel's own end confirms it.
    // One shot: power_watch_tick deletes the timer itself, as the uninstall
    // watch does (no repeat count, which would have LVGL delete it as well).
    g_power_watch = lv_timer_create(power_watch_tick, kPowerGiveUpMs, &view_model);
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
    // Entering a page must not block on the engine. Tab rebuilds the screen,
    // and this probe used to run while the key was still being handled --
    // reachable() alone waits out its timeout when the engine is down, which
    // is the worst Tab of all. g_checked already means "we have an answer to
    // draw", so it doubles as the flag that lets a revisit skip the probe.
    if (!service::skip_entry_fetch(g_checked)) {
        client.set_timeout_ms(1200);
        g_service_up = client.reachable();
        g_checked = true;
        probe_autostart();
        probe_hotspot();
        probe_boot(client);
    }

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
    const board::Type t = board::type(assets());
    {
        const char* verdict = !g_checked   ? "unchecked"
                            : g_service_up ? "service up"
                                           : "no service";
        board::head(content_, "Panel " P4WNP1_PANEL_VERSION, verdict,
                    !g_checked ? p.text_disabled : (g_service_up ? p.success : p.error), t, p,
                    !g_checked ? board::Piece::Off
                               : (g_service_up ? board::Piece::Live : board::Piece::Fault));
    }

    // --- action list, standard geometry with scrolling --------------------
    const int count = kSystemActionRows;
    const int visible = list_rows_that_fit(state != 0);
    const int first = list_first_row(cursor, count, visible);

    // The rows that cannot be undone are told apart by colour, not by a gap:
    // a 4 px gap pushed the sixth row under the hint bar and made the list
    // jump as it scrolled past it.
    for (int row = 0; row < visible && first + row < count; ++row) {
        const int index = first + row;
        const bool here = index == cursor;
        const bool grave = kRows[index].grave;
        const int y = kListTop + row * kListPitch;

        if (here) {
            make_selection_band(content_, metric::kGutter - 3, y,
                                kScreenWidth - (metric::kGutter * 2) + 6,
                                face(f_value), p.brass);
        }

        auto* name = lv_label_create(content_);
        lv_label_set_text(name, kRows[index].name);
        lv_obj_set_style_text_font(name, here ? face(f_value) : face(f_label), 0);
        lv_obj_set_style_text_color(name, grave ? p.error : (here ? p.text : p.text_secondary), 0);
        if (grave && !here) {
            lv_obj_set_style_text_opa(name, LV_OPA_80, 0);
        }
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter, y);

        // The settings among the rows carry their state at the right edge:
        // a piece on its square when on, an empty square when off.
        const auto draw_toggle = [&](int ty, bool on) {
            board::setting(content_, ty, on, t, p, metric::kGutter + 4);
        };

        if (index == static_cast<int>(SystemAction::AutoStart) && g_autostart_known)
            draw_toggle(y, g_autostart_on);
        if (index == static_cast<int>(SystemAction::Hotspot) && g_hotspot_known)
            draw_toggle(y, g_hotspot_on);
        if (index == static_cast<int>(SystemAction::Sharing) && g_sharing_known)
            draw_toggle(y, g_sharing_on);
        if (index == static_cast<int>(SystemAction::BootDefault) && g_boot_default_known)
            draw_toggle(y, g_boot_default_on);
    }
    make_scroll_tick(content_, kListTop, first, visible, count, kListPitch, p.border, p.brass);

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
                    prompt = "Restore the last backup? It replaces current data.";
                    tone = p.error;
                    break;
                case SystemAction::Hotspot:
                    prompt = g_hotspot_on  ? "Turn hotspot off? Anything joined to it drops off."
                           : g_sharing_on  ? "Turn hotspot on? A phone can join and open the web console."
                                           : "Turn hotspot on? Local only: no internet.";
                    tone = p.brass;
                    break;
                case SystemAction::Uninstall:
                    prompt = g_uninstall_sure
                        ? "Last check: this cannot be undone. Remove it?"
                        : "Remove P4wnP1 and everything it stored?";
                    tone = p.error;
                    break;
                case SystemAction::Sharing:
                    prompt = g_sharing_on
                        ? "Stop sharing internet? Hotspot stays, local only."
                        : "Share this Wi-Fi's internet with the hotspot?";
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
    auto* band = view::board::band(content_, p, false);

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
            case SystemAction::Uninstall:
                hint = g_uninstall_sure ? "Y remove everything    N cancel"
                                        : "Y continue    N cancel";
                break;
            default: break;
        }
        view::board::key_hints(band, hint, view::board::type(assets()), p, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
