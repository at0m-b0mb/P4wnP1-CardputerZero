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
    // acknowledged == true when the user finished the walkthrough (clear the
    // one-time creds); false when they skipped it (mark it shown, but leave the
    // creds so a later manual open can still display them).
    using FinishFn = std::function<void(bool acknowledged)>;

    Onboarding(lv_obj_t* parent,
               viewmodel::BaseViewModel& view_model,
               app::AssetManager& assets);

    void build() override;
    void set_on_finish(FinishFn on_finish);

    void show();
    void hide();
    bool visible() const;

    // Feed a key while visible. Returns true if it was consumed (always, when
    // visible). Arrows/Enter move through the steps; Enter on the last step
    // finishes; Esc skips.
    bool handle_key(uint32_t key);

private:
    void render_step();
    void finish(bool acknowledged);
    void apply_theme();
    static void theme_observer_cb(lv_observer_t* observer, lv_subject_t* subject);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_{nullptr};
    lv_obj_t* badge_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* footer_{nullptr};
    int step_{0};
    service::FirstRunCreds creds_{};
    FinishFn on_finish_{};
};

} // namespace view::widgets
