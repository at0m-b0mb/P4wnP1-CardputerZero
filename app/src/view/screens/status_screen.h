/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "base_screen.h"
#include "freshness.h"
#include "status_parse.h"

namespace screen {

// How often the panel asks, and how long a successful read may go unrefreshed
// before the screen says the polling itself has stopped. The second is much
// larger than the first so an ordinary missed tick is not reported as a fault.
constexpr int kStatusPollMs = 5000;
constexpr int kStatusStaleMs = 20000;

class StatusScreen : public BaseScreen {
public:
    StatusScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~StatusScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();
    void render_hint();
    void poll();
    void refresh_link();

    static void poll_timer_cb(lv_timer_t* timer);
    static void link_timer_cb(lv_timer_t* timer);
    static void nav_cursor_changed(lv_observer_t* observer, lv_subject_t* subject);
    static void theme_changed(lv_observer_t* observer, lv_subject_t* subject);

    lv_obj_t* content_{nullptr};
    lv_obj_t* hint_{nullptr};
    // The Target row's value, so a link change rewrites one label instead of
    // rebuilding the page. Null whenever the row is not on screen.
    lv_obj_t* target_value_{nullptr};
    // The reading's clock (docs/UI.md): advanced by the link timer, so it
    // moves in real time between polls.
    lv_obj_t* clock_{nullptr};
    int shown_link_{-1};
    lv_timer_t* poll_timer_{nullptr};
    lv_timer_t* link_timer_{nullptr};
};

} // namespace screen
