/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The first-run walkthrough: a full-screen overlay shown once, the first time
 * the panel starts on a device that has not been set up. It teaches the layout,
 * then shows the one thing a new owner cannot get anywhere else -- the admin
 * login and a Wi-Fi join QR -- and on the final step clears the one-time
 * credential from the device.
 *
 * Built on lv_layer_top() like HelpPopup, so it floats above whatever screen is
 * loaded. Driven entirely from the keyboard via handle_key().
 */

#pragma once

#include <string>

#include "base_widget.h"
#include "creds_source.h"

#include <functional>

namespace app {
class AssetManager;
}

namespace viewmodel {
class BaseViewModel;
}

namespace view::widgets {

class Onboarding : public BaseWidgets {
public:
    // acknowledged == true only when the user finished the walkthrough AND the
    // admin password was actually on screen: acknowledging shreds every copy,
    // so a password that never arrived must not be acknowledged away. Skipped,
    // or finished before the password arrived: false, the creds stay, and the
    // walkthrough comes back on the next open (see pending_firstrun_creds).
    using FinishFn = std::function<void(bool acknowledged)>;

    Onboarding(lv_obj_t* parent,
               viewmodel::BaseViewModel& view_model,
               app::AssetManager& assets);

    void build() override;
    void set_on_finish(FinishFn on_finish);

    void show();
    // Just the hotspot card (name, key, QR, console address), shown when the
    // owner turns the hotspot on. Never the admin password: that is shown once,
    // in the walkthrough. Enter or Esc closes it; it acknowledges nothing.
    // Does nothing while the walkthrough itself is up.
    void show_hotspot_card();
    void hide();
    bool visible() const;
    // True while the walkthrough is up holding a one-time admin password. The
    // remote mirror withholds the screen then: the password exists to reach
    // whoever stands over the device, never a browser.
    bool holds_secret() const;

    // Feed a key while visible. Returns true if it was consumed (always, when
    // visible). Arrows/Enter move through the steps; Enter on the last step
    // finishes; Esc skips.
    bool handle_key(uint32_t key);

private:
    void render_step();
    void render_signin(const lv_font_t* f_small, const lv_font_t* f_value);
    void render_hotspot(const lv_font_t* f_small, const lv_font_t* f_value);
    void finish(bool acknowledged);
    void apply_theme();
    static void theme_observer_cb(lv_observer_t* observer, lv_subject_t* subject);
    static void creds_timer_cb(lv_timer_t* timer);
    void stop_creds_timer();

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_{nullptr};
    lv_obj_t* badge_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* footer_{nullptr};
    lv_obj_t* rank_box_{nullptr};
    std::string footer_spec_;
    int progress_{0};
    int progress_count_{1};
    void set_footer(const std::string& spec);
    void set_progress(int index, int count);
    void show_word_badge();
    int step_{0};
    service::FirstRunCreds creds_{};
    // The panel can open before the engine's first boot has handed the creds
    // down (seen on a fresh install: the walkthrough rendered ~20 s before the
    // handoff). While the walkthrough is up the creds are re-read every second
    // and the step redrawn when they land.
    lv_timer_t* creds_timer_{nullptr};
    bool password_shown_{false};
    bool hotspot_card_{false};  // showing only the hotspot card, not the tour
    FinishFn on_finish_{};
};

// The System page turns the hotspot on; the card lives with the shortcut
// controller. This is the one wire between them.
void set_hotspot_card_handler(std::function<void()> handler);
void request_hotspot_card();

} // namespace view::widgets
