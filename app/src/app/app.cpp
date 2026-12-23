/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"
#include "dev_env.h"

#include "network_custody_runtime.h"

#include "application_config.h"
#include "asset_manager.h"
#include "creds_source.h"
#include "help_popup.h"
#include "input_activity.h"
#include "logger.h"
#include "engine_setup.h"
#include "onboarding.h"
#include "linux_input.h"
#include "screenshot_service.h"
#include "screen_mirror.h"
#include "screen_manager.h"
#include "cable_screen.h"
#include "payloads_screen.h"
#include "loadouts_screen.h"
#include "jobs_screen.h"
#include "system_screen.h"
#include "network_screen.h"
#include "bluetooth_screen.h"
#include "base_viewmodel.h"
#include "theme.h"
#include "toast.h"

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <signal.h>
#include <unistd.h>
#include <memory>
#include <string>
#include <vector>

#if USE_DESKTOP
#include "desktop_simulator_frame.h"
#endif

#if !USE_DESKTOP
#if APP_USE_DRM
#include "src/drivers/display/drm/lv_linux_drm.h"
#else
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#endif
#endif

#ifndef APP_FRAMEBUFFER_DEVICE
#define APP_FRAMEBUFFER_DEVICE "/dev/fb0"
#endif

#ifndef APP_DRM_DEVICE
#define APP_DRM_DEVICE "/dev/dri/card0"
#endif

#ifndef APP_DRM_CONNECTOR_ID
#define APP_DRM_CONNECTOR_ID -1
#endif

#ifndef APP_CONFIG_FILE
#define APP_CONFIG_FILE "p4wnp1_panel.conf"
#endif

namespace app {
namespace {

// SIGTERM is how the package asks a running panel to go (prerm, on removal
// and on the panel's own Uninstall). Without a handler it killed the process
// mid-frame and left the mirror socket behind; now the loop ends the normal
// way, the same as holding Esc.
volatile std::sig_atomic_t g_terminate = 0;
void on_terminate(int) { g_terminate = 1; }

void quit_requested_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* running = static_cast<bool*>(lv_observer_get_user_data(observer));
    if (running && lv_subject_get_int(subject)) {
        *running = false;
    }
}

struct DarkModePersistence {
    std::string config_path;
    bool last_dark_mode;
};

std::string writable_config_path() {
#if USE_DESKTOP
    return APP_CONFIG_FILE;
#else
    if (const char* xdg_config_home = std::getenv("XDG_CONFIG_HOME")) {
        const std::filesystem::path root(xdg_config_home);
        if (!root.empty() && root.is_absolute()) {
            return (root / "p4wnp1_panel" / "p4wnp1_panel.conf").string();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path root(home);
        if (!root.empty() && root.is_absolute()) {
            return (root / ".config" / "p4wnp1_panel" / "p4wnp1_panel.conf").string();
        }
    }
    return APP_CONFIG_FILE;
#endif
}

// The starting point for a load-modify-save of the user's config.
//
// The user's file when there is one. When there is not yet -- the first save
// on a fresh install -- the packaged defaults the panel actually started
// from, so that first save does not replace what /etc said with built-in
// defaults. False when the user's file exists but could not be read: saving
// then would overwrite a config we never saw with defaults, so the caller
// must not save at all.
bool load_config_for_update(const std::string& user_path,
                            ApplicationConfig& config,
                            std::string& error) {
    std::error_code filesystem_error;
    if (std::filesystem::exists(user_path, filesystem_error)) {
        return load_application_config(user_path, config, error);
    }
    if (filesystem_error) {
        error = "could not check " + user_path + ": " + filesystem_error.message();
        return false;
    }
    if (user_path != APP_CONFIG_FILE) {
        std::string ignored;
        load_application_config(APP_CONFIG_FILE, config, ignored);  // defaults if absent
    }
    return true;
}

void persist_dark_mode_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* persistence = static_cast<DarkModePersistence*>(lv_observer_get_user_data(observer));
    if (!persistence) {
        return;
    }
    const bool dark_mode = lv_subject_get_int(subject) != 0;
    if (dark_mode == persistence->last_dark_mode) {
        return;
    }
    persistence->last_dark_mode = dark_mode;

    // Load-modify-save: both keys in [application] are rewritten from this
    // struct, so read the current file first to carry setup_shown through
    // rather than resetting it to its default on every theme toggle.
    ApplicationConfig config;
    std::string error;
    if (!load_config_for_update(persistence->config_path, config, error)) {
        LOG_WARN("not saving dark_mode: {} could not be read ({})",
                 persistence->config_path, error);
        return;
    }
    config.dark_mode = dark_mode;
    if (save_application_config(persistence->config_path, config, error)) {
        LOG_INFO("saved config: {} (dark_mode={})",
                 persistence->config_path,
                 config.dark_mode ? "yes" : "no");
    } else {
        LOG_WARN("failed to save config {}: {}", persistence->config_path, error);
    }
}

class ShortcutController {
public:
    ShortcutController(viewmodel::BaseViewModel& view_model, AssetManager& assets)
        : view_model_(view_model),
          toast_(std::make_unique<view::widgets::Toast>(lv_layer_top(), view_model, assets)),
          help_popup_(std::make_unique<view::widgets::HelpPopup>(lv_layer_top(), view_model, assets)),
          onboarding_(std::make_unique<view::widgets::Onboarding>(lv_layer_top(), view_model, assets)),
          engine_setup_(std::make_unique<view::widgets::EngineSetup>(lv_layer_top(), view_model, assets)) {
        toast_->build();
        help_popup_->build();
        onboarding_->build();
        engine_setup_->build();
        platform::set_global_key_listener(global_key_listener, this);
        platform::set_key_release_listener(key_release_listener, this);
        // Turning the hotspot on (System page) brings up its card: name, key,
        // QR and address, the way the walkthrough showed them, minus the
        // one-time admin password.
        view::widgets::set_hotspot_card_handler([this] {
            help_popup_->hide();
            toast_->hide();
            onboarding_->show_hotspot_card();
        });
    }

    void set_onboarding_finish(view::widgets::Onboarding::FinishFn on_finish) {
        onboarding_->set_on_finish(std::move(on_finish));
    }

    void show_onboarding() {
        onboarding_->show();
    }

    void set_engine_setup_close(view::widgets::EngineSetup::CloseFn on_close) {
        engine_setup_->set_on_close(std::move(on_close));
    }

    void show_engine_setup(const service::engine::Bundle& bundle, service::engine::Need need) {
        help_popup_->hide();
        toast_->hide();
        engine_setup_->show(bundle, need);
    }

    bool showing_secret() const {
        return (onboarding_ && onboarding_->holds_secret()) ||
               (engine_setup_ && engine_setup_->takes_password());
    }

    ~ShortcutController() {
        view::widgets::set_hotspot_card_handler(nullptr);
        platform::clear_key_release_listener(key_release_listener, this);
        platform::clear_global_key_listener(global_key_listener, this);
    }

private:
    bool handle_key(uint32_t key, bool long_pressed) {
        // Before anything decides what the key MEANS: the polls read this to
        // stay off the UI thread while the operator is still pressing
        // (service/input_activity.h).
        service::note_key_activity();

        if (key == platform::kKeyPrintScreen) {
            // Never while the walkthrough holds the one-time admin password:
            // the capture is a PNG in ~/Pictures/Screenshots that outlives the
            // shred the acknowledgement triggers. The remote mirror withholds
            // the same frames for the same reason. Swallowed quietly, because
            // a toast would be drawn over the password it is protecting.
            if (showing_secret()) {
                if (!long_pressed) {
                    LOG_INFO("screenshot refused: the admin password is on screen");
                }
                return true;
            }
            if (!long_pressed) {
                const auto result = platform::screenshot::capture_active_screen();
                if (result.success) {
                    LOG_INFO("screenshot saved: {}", result.path);
                    toast_->show_highlighted("Saved to ",
                                             result.path,
                                             "",
                                             view::widgets::ToastTone::Success,
                                             5200,
                                             true);
                }
                else {
                    LOG_WARN("screenshot failed: {}", result.error);
                    toast_->show("Screenshot failed: " + result.error,
                                 view::widgets::ToastTone::Error,
                                 3200);
                }
            }
            return true;
        }

        // The engine installer comes before everything, the walkthrough
        // included, and owns the keyboard while it is up (its password field
        // takes every printable key as text).
        if (engine_setup_->visible()) {
            if (!long_pressed) {
                return engine_setup_->handle_key(key);
            }
            return true;
        }

        // First-run walkthrough owns the keyboard while it is up: steps advance
        // on arrows/Enter, Esc skips. Everything else (help, Tab, page keys) is
        // swallowed so a stray key cannot drive the screen behind it. Placed
        // after the screenshot key so a step can still be captured.
        if (onboarding_->visible()) {
            if (!long_pressed) {
                return onboarding_->handle_key(key);
            }
            return true;
        }

        if (key == platform::kKeyHelp) {
            if (!long_pressed) {
                toast_->hide();
                if (help_popup_->visible()) {
                    help_popup_->hide();
                }
                else {
                    help_popup_->show(view_model_.current_page());
                }
            }
            return true;
        }

        if (help_popup_->visible()) {
            if (key == LV_KEY_ESC && !long_pressed) {
                help_popup_->hide();
            }
            return true;
        }

        // The payload filter owns the keyboard while it is open: the input
        // layer is in text entry, so every printable key edits the query (a
        // letter is a letter here, not a page command), arrows move the
        // filtered cursor, Enter keeps the filter and closes the box, Esc
        // clears it. Placed before Tab and the page blocks so none of them
        // fire while the operator is typing a filter.
        if (view_model_.current_page() == model::AppPage::Payloads &&
            screen::payload_filter_open() && !long_pressed) {
            const int rows = screen::payload_count();
            switch (key) {
                case LV_KEY_UP:
                    view_model_.move_gadget_cursor(-1, rows);
                    break;
                case LV_KEY_DOWN:
                    view_model_.move_gadget_cursor(1, rows);
                    break;
                case LV_KEY_ENTER:
                    screen::close_payload_filter(view_model_, true);   // keep the filter
                    break;
                case LV_KEY_ESC:
                    screen::close_payload_filter(view_model_, false);  // clear the filter
                    break;
                case LV_KEY_DEL:
                case LV_KEY_BACKSPACE:
                    screen::payload_filter_backspace(view_model_);
                    break;
                default:
                    if (key >= 0x20 && key < 0x7f) {
                        screen::payload_filter_append(static_cast<char>(key), view_model_);
                    }
                    break;
            }
            // Keep the input layer's text mode in step: as soon as the filter
            // closes, letters are page commands again.
            platform::set_text_entry(screen::payload_filter_open());
            return true;
        }

        // The Rehearsal owns the keyboard while it plays (deploy_state 6): Space
        // plays or pauses, the arrows scrub a step at a time, Enter leaves the
        // replay for the Run confirm, Esc goes back. Placed before Tab and the
        // page blocks, like the filter, so none of them fire mid-replay; Tab and
        // Stop still work, because leaving or stopping should never be trapped.
        if (view_model_.current_page() == model::AppPage::Payloads &&
            view_model_.deploy_state() == 6 && !long_pressed) {
            switch (key) {
                case ' ':
                    screen::rehearsal_toggle_play(view_model_);
                    break;
                case LV_KEY_LEFT:
                    screen::rehearsal_step(view_model_, -1);
                    break;
                case LV_KEY_RIGHT:
                    screen::rehearsal_step(view_model_, 1);
                    break;
                case LV_KEY_ENTER:
                    view_model_.set_deploy_state(1);  // watched it; arm the Run confirm
                    break;
                case LV_KEY_ESC:
                    screen::close_rehearsal(view_model_);
                    break;
                case 's':
                case 'S':
                    screen::cancel_all_payloads(view_model_);
                    break;
                case '\t':
                    view_model_.toggle_page();
                    break;
                default:
                    break;  // every other key is inert while rehearsing
            }
            return true;
        }

        // Tab walks to the next page from anywhere: Status -> Cable ->
        // Payloads -> Loadouts -> Jobs -> System -> back to Status. On a device
        // with no pointer this is the single key that makes every page
        // reachable -- without it the home row's "enter the tools" icon only
        // ever reaches Cable and the four pages past it are stranded. ESC is
        // the matching "back to home"; the two together are the whole
        // page-to-page model the hint bars and help popup already promise.
        if (key == '\t' && !long_pressed) {
            view_model_.toggle_page();
            return true;
        }

        // Loadouts screen: deploy a stored bundle, pin one to boot, delete
        // one. All three pause on the same band, which is why the band
        // remembers WHICH it is asking about.
        if (view_model_.current_page() == model::AppPage::Loadouts && !long_pressed) {
            const int rows = screen::loadout_count();
            switch (key) {
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(-1, rows);
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(1, rows);
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0 && rows > 0)
                        screen::arm_loadout_action(view_model_, screen::LoadoutAction::Deploy);
                    return true;
                case 'b':
                case 'B':
                    if (view_model_.deploy_state() == 0 && rows > 0)
                        screen::arm_loadout_action(view_model_, screen::LoadoutAction::SetStartup);
                    return true;
                case LV_KEY_DEL:
                    if (view_model_.deploy_state() == 0 && rows > 0)
                        screen::arm_loadout_action(view_model_, screen::LoadoutAction::Delete);
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        screen::confirm_loadout_action(view_model_);
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Jobs screen: S stops all, Up/Down/Enter/Del manage stored TAS sets.
        if (view_model_.current_page() == model::AppPage::Jobs && !long_pressed) {
            switch (key) {
                case 's':
                case 'S':
                    screen::cancel_all_jobs(view_model_);
                    return true;
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0 &&
                        screen::job_count() == 0) {
                        view_model_.move_gadget_cursor(-1, screen::stored_tas_count());
                    }
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0 &&
                        screen::job_count() == 0) {
                        view_model_.move_gadget_cursor(1, screen::stored_tas_count());
                    }
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0 &&
                        screen::job_count() == 0 &&
                        screen::stored_tas_count() > 0) {
                        screen::arm_deploy_tas(view_model_);
                    }
                    return true;
                case LV_KEY_DEL:
                case LV_KEY_BACKSPACE:
                    if (view_model_.deploy_state() == 0 &&
                        screen::job_count() == 0 &&
                        screen::stored_tas_count() > 0) {
                        screen::arm_delete_tas(view_model_);
                    }
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        if (screen::jobs_action() == screen::JobsAction::DeployTAS) {
                            screen::confirm_deploy_tas(view_model_);
                        } else if (screen::jobs_action() == screen::JobsAction::DeleteTAS) {
                            screen::confirm_delete_tas(view_model_);
                        }
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // System screen: identify, reboot, shut down.
        if (view_model_.current_page() == model::AppPage::System && !long_pressed) {
            switch (key) {
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(-1, screen::kSystemActionRows);
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(1, screen::kSystemActionRows);
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0)
                        screen::activate_system_row(view_model_);
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        screen::confirm_system_action(view_model_);
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Payloads screen: move the cursor, run under confirmation, stop all.
        if (view_model_.current_page() == model::AppPage::Payloads && !long_pressed) {
            const int rows = screen::payload_count();
            switch (key) {
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(-1, rows);
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(1, rows);
                    return true;
                case LV_KEY_ENTER:
                    // From the list or the Inspector, Enter arms the Run
                    // confirm: inspecting is a step on the way to firing.
                    if (rows > 0 && (view_model_.deploy_state() == 0 ||
                                     view_model_.deploy_state() == 5)) {
                        view_model_.set_deploy_state(1);
                    }
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        screen::run_selected_payload(view_model_);
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                case 's':
                case 'S':
                    // Stop needs no confirmation: it only ever reduces what
                    // the attached host is being told.
                    screen::cancel_all_payloads(view_model_);
                    return true;
                case '/':
                    // Open the name filter. Only from the list (deploy_state 0),
                    // so it never interrupts a confirm, a run, or the inspector.
                    // No rows>0 guard: a filter that currently matches nothing
                    // must still be re-openable to fix the query.
                    if (view_model_.deploy_state() == 0) {
                        screen::open_payload_filter(view_model_);
                        platform::set_text_entry(screen::payload_filter_open());
                    }
                    return true;
                case 'i':
                case 'I':
                    // Inspect: open or close the Inspector for the selected
                    // payload. Only from the list or the Inspector itself, so
                    // it never interrupts a confirm, a run, or a result.
                    if (view_model_.deploy_state() == 0 && rows > 0) {
                        view_model_.set_deploy_state(5);
                    }
                    else if (view_model_.deploy_state() == 5) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                case 'r':
                case 'R':
                    // Rehearse: play the selected payload on screen, nothing
                    // attached. From the list or the Inspector (its natural next
                    // step), never over a confirm or a run.
                    if (rows > 0 && (view_model_.deploy_state() == 0 ||
                                     view_model_.deploy_state() == 5)) {
                        screen::open_rehearsal(view_model_);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Cable screen: move the cursor and toggle a function. Selection is
        // local only -- nothing here reaches the USB controller until a deploy
        // is confirmed, which is what the footer on that screen says.
        if (view_model_.current_page() == model::AppPage::Cable && !long_pressed) {
            switch (key) {
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(-1, screen::kGadgetRows);
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(1, screen::kGadgetRows);
                    return true;
                case LV_KEY_LEFT:
                    if (view_model_.deploy_state() == 1 &&
                        screen::cable_action() == screen::CableAction::Preset) {
                        screen::cycle_usb_preset(-1);
                        view_model_.notify_deploy_state();
                    } else if (view_model_.deploy_state() == 0) {
                        view_model_.move_gadget_cursor(-3, screen::kGadgetRows);
                    }
                    return true;
                case LV_KEY_RIGHT:
                    if (view_model_.deploy_state() == 1 &&
                        screen::cable_action() == screen::CableAction::Preset) {
                        screen::cycle_usb_preset(1);
                        view_model_.notify_deploy_state();
                    } else if (view_model_.deploy_state() == 0) {
                        view_model_.move_gadget_cursor(3, screen::kGadgetRows);
                    }
                    return true;
                case ' ':
                    if (view_model_.deploy_state() == 0)
                        view_model_.toggle_selected_gadget(screen::kGadgetRows);
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0 &&
                        !screen::selection_over_budget(view_model_)) {
                        // A plain Enter is always a deploy of the toggles. An
                        // L cancelled with N or Esc used to leave the band in
                        // preset mode, so this Enter asked "Load USB preset
                        // X?" and Y loaded a preset nobody had picked.
                        screen::reset_cable_action();
                        view_model_.set_deploy_state(1);
                    }
                    return true;
                case 'l':
                case 'L':
                    if (view_model_.deploy_state() == 0) {
                        screen::arm_usb_preset(view_model_);
                    }
                    return true;
                case 'd':
                case 'D':
                    // The mass-storage disk. Local only, like the toggles:
                    // nothing reaches the host until a deploy is confirmed.
                    if (view_model_.deploy_state() == 0) {
                        screen::choose_disk(view_model_);
                        view_model_.notify_deploy_state();
                    }
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        if (screen::cable_action() == screen::CableAction::Preset) {
                            screen::confirm_usb_preset(view_model_);
                        } else {
                            screen::deploy_selected(view_model_);
                        }
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        screen::reset_cable_action();
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Network screen: Wi-Fi or Ethernet view, toggled by E. Each has a
        // list with Deploy (Enter) and Delete (Del) confirm bands.
        if (view_model_.current_page() == model::AppPage::Network && !long_pressed) {
            const bool eth = screen::network_view() == screen::NetworkView::Ethernet;
            const int rows = eth ? screen::ethernet_stored_count()
                                 : screen::wifi_template_count();
            const bool ap_up = !eth && screen::network_ap_active();
            // The join card is a read-only view: Q or Esc closes it, and
            // nothing else may act on the list hidden behind it. Tab is not
            // caught, so the page can still be left.
            if (screen::network_join_card_open()) {
                if (key == 'q' || key == 'Q' || key == LV_KEY_ESC) {
                    screen::toggle_network_join_card(view_model_);
                    return true;
                }
                if (key != LV_KEY_NEXT && key != '\t') {
                    return true;
                }
            }
            switch (key) {
                case 'q':
                case 'Q':
                    screen::toggle_network_join_card(view_model_);
                    return true;
                case 'e':
                case 'E':
                    if (view_model_.deploy_state() == 0) {
                        screen::toggle_network_view(view_model_);
                    }
                    return true;
                case LV_KEY_UP:
                    if (!ap_up && view_model_.deploy_state() == 0) {
                        view_model_.move_gadget_cursor(-1, rows);
                    }
                    return true;
                case LV_KEY_DOWN:
                    if (!ap_up && view_model_.deploy_state() == 0) {
                        view_model_.move_gadget_cursor(1, rows);
                    }
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0) {
                        if (eth) {
                            if (rows > 0) screen::arm_ethernet_apply(view_model_);
                        } else {
                            if (ap_up || rows > 0) screen::arm_network_apply(view_model_);
                        }
                    }
                    return true;
                case LV_KEY_DEL:
                case LV_KEY_BACKSPACE:
                    if (view_model_.deploy_state() == 0 && !ap_up && rows > 0) {
                        if (eth) screen::arm_ethernet_delete(view_model_);
                        else     screen::arm_network_delete(view_model_);
                    }
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        if (eth) {
                            if (screen::network_action() == screen::NetworkAction::Delete)
                                screen::confirm_ethernet_delete(view_model_);
                            else
                                screen::confirm_ethernet_apply(view_model_);
                        } else {
                            if (screen::network_action() == screen::NetworkAction::Delete)
                                screen::confirm_network_delete(view_model_);
                            else
                                screen::confirm_network_apply(view_model_);
                        }
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Bluetooth screen: list of stored BT configs. Enter deploys, Del
        // removes, same confirm band as the other list pages.
        if (view_model_.current_page() == model::AppPage::Bluetooth && !long_pressed) {
            const int rows = screen::bluetooth_stored_count();
            switch (key) {
                case LV_KEY_UP:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(-1, rows);
                    return true;
                case LV_KEY_DOWN:
                    if (view_model_.deploy_state() == 0)
                        view_model_.move_gadget_cursor(1, rows);
                    return true;
                case LV_KEY_ENTER:
                    if (view_model_.deploy_state() == 0 && rows > 0)
                        screen::arm_bluetooth_action(view_model_, screen::BluetoothAction::Deploy);
                    return true;
                case LV_KEY_DEL:
                    if (view_model_.deploy_state() == 0 && rows > 0)
                        screen::arm_bluetooth_action(view_model_, screen::BluetoothAction::Delete);
                    return true;
                case 'y':
                case 'Y':
                    if (view_model_.deploy_state() == 1) {
                        view_model_.set_deploy_state(2);
                        lv_refr_now(nullptr);
                        screen::confirm_bluetooth_action(view_model_);
                    }
                    return true;
                case 'n':
                case 'N':
                    if (view_model_.deploy_state() != 0) {
                        view_model_.set_deploy_state(0);
                    }
                    return true;
                default:
                    break;
            }
        }

        // Status screen (the home row): any arrow key moves the focus ring
        // across the five action icons; Enter runs the highlighted one. Up/Down
        // are the keys the first-time operator reaches for on a 4-way keypad,
        // so the icons answer to those as well as to Left/Right -- the focus
        // ring is a one-dimensional row, which arrow does the walking does not
        // matter.
        if (view_model_.current_page() == model::AppPage::Status && !long_pressed) {
            switch (key) {
                case LV_KEY_LEFT:
                case LV_KEY_UP:
                    view_model_.move_nav_cursor(-1);
                    return true;
                case LV_KEY_RIGHT:
                case LV_KEY_DOWN:
                    view_model_.move_nav_cursor(1);
                    return true;
                case LV_KEY_ENTER:
                    view_model_.activate_nav(view_model_.nav_cursor());
                    return true;
                default:
                    break;
            }
        }

        // On the Cable screen, Esc first dismisses a confirm or a result; only
        // once the screen is idle does it mean "go back".
        if (view_model_.current_page() != model::AppPage::Status &&
            key == LV_KEY_ESC && !long_pressed && view_model_.deploy_state() != 0) {
            if (view_model_.current_page() == model::AppPage::Cable) {
                screen::reset_cable_action();
            }
            view_model_.set_deploy_state(0);
            return true;
        }

        // From any sub-page with nothing armed, Esc returns to the home row --
        // the "Back" that every sub-page's hint bar promises. On Status, Esc
        // falls through to the hold-to-exit handling below instead.
        if (view_model_.current_page() != model::AppPage::Status &&
            key == LV_KEY_ESC && !long_pressed) {
            view_model_.show_status_page();
            return true;
        }

        const bool is_escape = key == LV_KEY_ESC;
        const bool is_home_exit_key =
            key == '4' &&
            ((!long_pressed && view_model_.current_page() == model::AppPage::Status) ||
             (long_pressed && exit_key_pressed_ == key));
        if (!is_escape && !is_home_exit_key) {
            return false;
        }

        if (long_pressed) {
            if (exit_key_pressed_ == key && exit_armed_) {
                toast_->hide();
                view_model_.request_quit();
            }
        }
        else {
            exit_key_pressed_ = key;
            exit_armed_ = view_model_.current_page() == model::AppPage::Status;
            if (exit_armed_) {
                toast_->show_persistent_highlighted("Hold ",
                                                    "ESC",
                                                    " to exit",
                                                    view::widgets::ToastTone::Warning);
            }
        }
        return true;
    }

    void handle_release(uint32_t key) {
        if (key != exit_key_pressed_) {
            return;
        }

        if (exit_armed_) {
            toast_->hide();
        } else if (key == LV_KEY_ESC &&
                   view_model_.current_page() == model::AppPage::Cable) {
            view_model_.show_status_page();
        }
        exit_key_pressed_ = 0;
        exit_armed_ = false;
    }

    static bool global_key_listener(uint32_t key,
                                    const char*,
                                    bool long_pressed,
                                    void* user_data) {
        auto* controller = static_cast<ShortcutController*>(user_data);
        return controller && controller->handle_key(key, long_pressed);
    }

    static void key_release_listener(uint32_t key, const char*, void* user_data) {
        auto* controller = static_cast<ShortcutController*>(user_data);
        if (controller) {
            controller->handle_release(key);
        }
    }

    viewmodel::BaseViewModel& view_model_;
    std::unique_ptr<view::widgets::Toast> toast_;
    std::unique_ptr<view::widgets::HelpPopup> help_popup_;
    std::unique_ptr<view::widgets::Onboarding> onboarding_;
    std::unique_ptr<view::widgets::EngineSetup> engine_setup_;
    uint32_t exit_key_pressed_{0};
    bool exit_armed_{false};
};

#if !USE_DESKTOP
// lv_delay_ms() with no delay callback BUSY-WAITS (lv_tick.c in LVGL 9.5),
// and on the device nothing set one -- only the SDL simulator does, inside
// LVGL's SDL driver. So the main loop's 5 ms "sleep" spun one of the CM0's
// cores at 100% for as long as the panel was open.
void sleep_ms(uint32_t ms) {
    if (ms > 0) {
        usleep(static_cast<useconds_t>(ms) * 1000U);
    }
}

lv_display_t* init_device_display() {
    lv_delay_set_cb(sleep_ms);

#if APP_USE_DRM
    auto* display = lv_linux_drm_create();
    if (!display) {
        return nullptr;
    }

    if (lv_linux_drm_set_file(display, APP_DRM_DEVICE, APP_DRM_CONNECTOR_ID) != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }

    platform::init_key_input(display);
    return display;
#else
    auto* display = lv_linux_fbdev_create();
    if (!display) {
        return nullptr;
    }

    if (lv_linux_fbdev_set_file(display, APP_FRAMEBUFFER_DEVICE) != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }

    platform::init_key_input(display);
    return display;
#endif
}
#endif

} // namespace

int Application::run() {
    logger::Logger::init();
    logger::Logger::set_tag("p4wnp1");

    lv_init();

    AssetManager assets;
    for (const auto& root : assets.roots()) {
        LOG_INFO("asset root: {}", root.string());
    }

    viewmodel::BaseViewModel view_model;
    const std::string user_config_path = writable_config_path();
    std::string loaded_config_path = APP_CONFIG_FILE;
    if (user_config_path != APP_CONFIG_FILE) {
        std::error_code filesystem_error;
        if (std::filesystem::is_regular_file(user_config_path, filesystem_error)) {
            loaded_config_path = user_config_path;
        }
    }

    ApplicationConfig config;
    std::string config_error;
    if (load_application_config(loaded_config_path, config, config_error)) {
        view_model.set_dark_mode(config.dark_mode);
        LOG_INFO("loaded config: {} (dark_mode={})",
                 loaded_config_path,
                 config.dark_mode ? "yes" : "no");
        if (!config_error.empty()) {
            LOG_WARN("config {}: {}", loaded_config_path, config_error);
        }

        // P4WNP1_PAGE=status|cable|payloads|loadouts|jobs|system: open
        // straight to a page. Used with P4WNP1_SHOT to capture each screen
        // without driving the keypad.
        if (const char* page = dev_getenv("P4WNP1_PAGE")) {
            const std::string want(page);
            if (want == "cable") {
                view_model.show_cable_page();
            }
            else if (want == "payloads") {
                view_model.show_payloads_page();
            }
            else if (want == "loadouts") {
                view_model.show_loadouts_page();
            }
            else if (want == "jobs") {
                view_model.show_jobs_page();
            }
            else if (want == "system") {
                view_model.show_system_page();
            }
            else if (want == "network") {
                view_model.enter_page(model::AppPage::Network);
            }
            else if (want == "bluetooth") {
                view_model.enter_page(model::AppPage::Bluetooth);
            }
            else {
                view_model.show_status_page();
            }
            LOG_INFO("opening page: {}", page);
        }

        // P4WNP1_ACTION picks WHICH question an armed confirm band is asking,
        // since several actions share one band. Screenshot tooling only.
        if (const char* action = dev_getenv("P4WNP1_ACTION")) {
            const std::string want(action);
            if (want == "deploy") {
                screen::set_pending_loadout_action(screen::LoadoutAction::Deploy);
            }
            else if (want == "startup") {
                screen::set_pending_loadout_action(screen::LoadoutAction::SetStartup);
            }
            else if (want == "delete") {
                screen::set_pending_loadout_action(screen::LoadoutAction::Delete);
            }
            else if (want == "reboot") {
                screen::set_pending_system_action(screen::SystemAction::Reboot);
            }
            else if (want == "shutdown") {
                screen::set_pending_system_action(screen::SystemAction::Shutdown);
            }
        }

        // P4WNP1_DEPLOY_STATE: open on a given Cable state. Screenshot
        // tooling, alongside P4WNP1_PAGE -- every state the operator can see
        // should be capturable without reproducing it by hand.
        if (const char* state = dev_getenv("P4WNP1_DEPLOY_STATE")) {
            view_model.set_deploy_state(std::atoi(state));
        }
    } else {
        LOG_WARN("failed to load config {}: {}; using defaults", loaded_config_path, config_error);
    }

#if USE_DESKTOP
    DesktopSimulatorFrame simulator_frame(assets);
    auto* display = simulator_frame.display();
#else
    auto* display = init_device_display();
#endif
    if (!display) {
        LOG_ERROR("failed to initialize display");
        return 1;
    }

    auto* standard_font = assets.load_standard_font(14);
    view::apply_lvgl_theme(display,
                           view_model.is_dark_mode(),
                           standard_font ? standard_font : LV_FONT_DEFAULT);

#if USE_DESKTOP
    simulator_frame.bind_dark_mode(view_model.dark_mode_subject());
#endif

    ScreenManager screen_manager(view_model, assets);
    screen_manager.start();
    ShortcutController shortcuts(view_model, assets);

    // First-run setup: on finish, persist the "shown" flag (load-modify-save so
    // dark_mode survives) and, only when the walkthrough was completed rather
    // than skipped, acknowledge the credential handoff so the root helper clears
    // the one-time copy. Skipping leaves the creds in place for a later open.
    shortcuts.set_onboarding_finish([user_config_path](bool acknowledged) {
        ApplicationConfig cfg;
        std::string error;
        if (!load_config_for_update(user_config_path, cfg, error)) {
            LOG_WARN("not saving setup_shown: {} could not be read ({})",
                     user_config_path, error);
        }
        else {
            cfg.setup_shown = true;
            if (!save_application_config(user_config_path, cfg, error)) {
                LOG_WARN("failed to persist setup_shown to {}: {}", user_config_path, error);
            }
        }
        if (acknowledged) {
            std::string ack_error;
            if (!service::acknowledge_firstrun(&ack_error)) {
                LOG_WARN("first-run acknowledgement: {}", ack_error);
            }
        }
    });
    // Also whenever an admin password is waiting to be seen: skipped, or the
    // tour finished before the handoff landed. setup_shown alone hid it for
    // good, and the creds were then readable nowhere in the panel.
    const bool tour_due = !config.setup_shown || service::pending_firstrun_creds();
    // The engine ships inside this package (the store installs one package
    // and refuses root services); when it is not installed, or is older than
    // the one inside, the installer comes first and the tour after it.
    const service::engine::Bundle engine_bundle = service::engine::read_bundle();
    const service::engine::Need engine_need =
        service::engine::need(engine_bundle, service::engine::installed_version());
    if (engine_need != service::engine::Need::None) {
        LOG_INFO("engine setup: the bundled engine {} is {}", engine_bundle.version,
                 engine_need == service::engine::Need::Update ? "newer than the installed one"
                                                              : "not installed");
        shortcuts.set_engine_setup_close([&shortcuts, engine_need, tour_due](bool installed) {
            // A fresh install made a new admin password: always the tour.
            // An update, or "Not now" on an update: the tour only if it was
            // due anyway. "Not now" on a first install: nothing to tour yet.
            if ((installed && engine_need == service::engine::Need::Install) ||
                (engine_need == service::engine::Need::Update && tour_due) ||
                service::pending_firstrun_creds()) {
                shortcuts.show_onboarding();
            }
        });
        shortcuts.show_engine_setup(engine_bundle, engine_need);
    }
    else if (tour_due) {
        LOG_INFO("first run: showing the setup walkthrough");
        shortcuts.show_onboarding();
    }

    DarkModePersistence dark_mode_persistence{user_config_path, view_model.is_dark_mode()};
    auto* dark_mode_observer = lv_subject_add_observer(view_model.dark_mode_subject(),
                                                        persist_dark_mode_observer,
                                                        &dark_mode_persistence);

    bool running = true;
    {
        struct sigaction sa {};
        sa.sa_handler = on_terminate;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, nullptr);
    }
    auto* quit_observer = lv_subject_add_observer(view_model.quit_requested_subject(),
                                                  quit_requested_observer,
                                                  &running);

    // Startup reconciliation: the crash-recovery half of the promise.
    //
    // If a previous run stopped NetworkManager and never got to put it back
    // -- killed, crashed, or the device yanked -- the marker is still on disk
    // and this is where the debt is settled. It runs before the UI so a
    // device that came up with no networking gets it back whether or not
    // anyone is looking at the screen.
    //
    // want_armed is false here on purpose. We cannot yet know whether a
    // network gadget is deployed, and the fail-safe direction is to hand
    // networking BACK: a panel that wrongly keeps it is a device the operator
    // cannot reach, while a panel that wrongly returns it merely re-arms on
    // the next deploy. "Borrowed, not seized" has to mean the error falls
    // that way.
    {
        const auto custody = service::netcustody::reconcile_now(
            service::netcustody::system_effects(), /*want_armed=*/false);
        if (!custody.ok) {
            // Not fatal. The panel is still worth running, and most of what
            // it does has nothing to do with networking.
            LOG_WARN("networking custody: {}", custody.error);
        }
        else if (custody.changed) {
            for (const auto& step : custody.did) {
                LOG_INFO("networking custody: {}", step);
            }
        }
    }

    LOG_INFO("LVGL app started at {}x{}", lv_display_get_horizontal_resolution(display),
             lv_display_get_vertical_resolution(display));

    // P4WNP1_KEYS=down,down,enter,y : replay keystrokes through the real
    // handler once the first screen has settled, then carry on to the shot.
    // This is the only way the key wiring gets exercised off-device.
    std::vector<uint32_t> replay_keys;
    if (const char* keys = dev_getenv("P4WNP1_KEYS")) {
        const std::string spec(keys);
        std::size_t at = 0;
        while (at <= spec.size()) {
            std::size_t comma = spec.find(',', at);
            if (comma == std::string::npos) {
                comma = spec.size();
            }
            std::string name = spec.substr(at, comma - at);
            // trim
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
                name.erase(name.begin());
            }
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
                name.pop_back();
            }
            if (!name.empty()) {
                uint32_t code = 0;
                if (name == "up")          code = LV_KEY_UP;
                else if (name == "down")   code = LV_KEY_DOWN;
                else if (name == "left")   code = LV_KEY_LEFT;
                else if (name == "right")  code = LV_KEY_RIGHT;
                else if (name == "enter")  code = LV_KEY_ENTER;
                else if (name == "esc")    code = LV_KEY_ESC;
                else if (name == "space")  code = ' ';
                else if (name == "del")    code = LV_KEY_DEL;
                else if (name == "tab")    code = '\t';
                else if (name == "help")   code = platform::kKeyHelp;
                else if (name.size() == 1) code = static_cast<uint32_t>(name[0]);
                if (code != 0) {
                    replay_keys.push_back(code);
                }
                else {
                    LOG_WARN("P4WNP1_KEYS: ignoring unknown key '{}'", name);
                }
            }
            if (comma == spec.size()) {
                break;
            }
            at = comma + 1;
        }
        LOG_INFO("key replay: {} keys queued", replay_keys.size());
    }
    std::size_t replayed = 0;
    int replay_at_ms = 450;

    // The web console's Panel page: this screen and this keyboard, through the
    // engine, behind its login. Keys go through the same handler as the board.
    //
    // A remote key is a full press and release through the same router as
    // the board's (it used to call the handler with the press alone, so a
    // remote Esc on Status left "Hold ESC to exit" up and the exit armed, and
    // 5-8 never reached the nav fallback). No lv_refr_now per key: the
    // mirror's frame is an lv_snapshot of the object tree, which lays itself
    // out, and pump() already waits one lv_timer_handler pass after keys
    // before it captures. A forced full redraw per key made a 16-key burst
    // cost 16 redraws on the CM0.
    platform::mirror::start(
        [](uint32_t key) { platform::inject_key_tap(key); },
        [&shortcuts] { return shortcuts.showing_secret(); });  // after the first screen has fetched and drawn

    // P4WNP1_SHOT=<ms>: let the UI settle, capture one frame, exit. This is how
    // the store screenshots in app-builder.json get made, and how a screen can
    // be reviewed by someone who does not have the device in front of them.
    int shot_after_ms = 0;
    if (const char* shot = dev_getenv("P4WNP1_SHOT")) {
        shot_after_ms = std::atoi(shot);
        if (shot_after_ms <= 0) {
            shot_after_ms = 700;
        }
        LOG_INFO("screenshot mode: capturing after {} ms", shot_after_ms);
    }
    // Measured, not counted: the loop no longer sleeps a fixed 5 ms.
    const uint32_t started_at = lv_tick_get();
    int elapsed_ms = 0;

    while (running && !g_terminate
#if USE_DESKTOP
           && simulator_frame.process_events()
#endif
    ) {
        const uint32_t until_next = lv_timer_handler();
        platform::mirror::pump();
        // Sleep until LVGL next has work, capped at 5 ms so the mirror's
        // queue and the key poll stay responsive. LV_NO_TIMER_READY is
        // 0xFFFFFFFF, which the cap absorbs.
        lv_delay_ms(until_next < 5 ? until_next : 5);

        elapsed_ms = static_cast<int>(lv_tick_elaps(started_at));

        if (replayed < replay_keys.size() && elapsed_ms >= replay_at_ms) {
            // Through exactly the path a real keypress takes -- press, release
            // and the nav-button fallback -- so the screenshot tooling
            // exercises the wiring and not just the drawing.
            const uint32_t key = replay_keys[replayed++];
            platform::inject_key_tap(key);
            lv_refr_now(nullptr);
            // Space the keys out so each one's render, and any RPC it makes,
            // completes before the next arrives.
            replay_at_ms = elapsed_ms + 160;
        }

        if (shot_after_ms > 0) {
            if (elapsed_ms >= shot_after_ms && replayed >= replay_keys.size()) {
                const auto result = platform::screenshot::capture_active_screen();
                if (result.success) {
                    LOG_INFO("screenshot saved: {}", result.path);
                }
                else {
                    LOG_WARN("screenshot failed: {}", result.error);
                }
                break;
            }
        }
    }

    platform::mirror::stop();

    if (quit_observer) {
        lv_observer_remove(quit_observer);
    }
    if (dark_mode_observer) {
        lv_observer_remove(dark_mode_observer);
    }

    return 0;
}

} // namespace app
