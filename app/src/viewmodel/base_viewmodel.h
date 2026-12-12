/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "subjects.h"
#include "base_model.h"

#include "lvgl.h"

namespace viewmodel {

class BaseViewModel {
public:
    BaseViewModel();
    ~BaseViewModel();

    BaseViewModel(const BaseViewModel&) = delete;
    BaseViewModel& operator=(const BaseViewModel&) = delete;

    lv_subject_t* title_subject();

    // Name the page whose screen is now actually built. The ScreenManager
    // calls this when it loads a screen, NOT enter_page, so the header can
    // never name a page whose rows are not yet on screen.
    void publish_loaded_page_title(model::AppPage page);
    lv_subject_t* greeting_subject();
    lv_subject_t* dark_mode_subject();
    lv_subject_t* current_page_subject();
    // Which gadget functions are selected (a bitmask over the Cable screen's
    // function table) and which row the keypad is on. Selection is local: it
    // is what WOULD be deployed, not what the device is presenting.
    lv_subject_t* gadget_mask_subject();
    lv_subject_t* gadget_cursor_subject();

    // Deploying is the first thing the panel does that changes something
    // outside the device, so it is a state the screen can see rather than a
    // function call that happens silently.
    //   0 idle  1 confirming  2 deploying  3 deployed  4 refused
    lv_subject_t* deploy_state_subject();
    int32_t deploy_state() const;
    void set_deploy_state(int32_t state);
    void notify_deploy_state();
    lv_subject_t* bold_text_subject();
    lv_subject_t* info_visible_subject();
    lv_subject_t* quit_requested_subject();

    bool is_dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    model::AppPage current_page() const;
    void show_status_page();
    void show_cable_page();
    void show_payloads_page();
    void show_loadouts_page();
    void show_jobs_page();
    void show_system_page();

    // Switch page, resetting the shared cursor and dismissing any armed
    // confirm band. Every page change goes through here.
    void enter_page(model::AppPage page);
    void toggle_page();

    // Home-row (Status screen) selection. The device has no pointer, so the
    // five action icons across the bottom are only reachable by key: Left and
    // Right move the highlight, Enter runs the highlighted action.
    lv_subject_t* nav_cursor_subject();
    int32_t nav_cursor() const;
    void move_nav_cursor(int delta);
    void activate_nav(int32_t index);

    void toggle_selected_gadget(int bit_count);
    void move_gadget_cursor(int delta, int row_count);

    // Put the cursor somewhere specific. Needed when the list under it got
    // shorter -- deleting the last row leaves a cursor pointing past the end,
    // and a cursor that silently lands on a different item is worse than one
    // that points at nothing.
    void set_gadget_cursor(int32_t index);
    int32_t gadget_mask() const;
    // Replace the whole selection, e.g. with what the engine has deployed.
    void set_gadget_mask(int32_t mask);
    int32_t gadget_cursor() const;
    void toggle_bold_text();
    void toggle_info();
    void request_quit();

private:
    void publish_all();

    model::BaseModel model_;
    reactive::StringSubject<32> title_subject_;
    reactive::StringSubject<32> greeting_subject_;
    reactive::BoolSubject dark_mode_subject_;
    reactive::IntSubject current_page_subject_;
    reactive::IntSubject gadget_mask_subject_;
    reactive::IntSubject gadget_cursor_subject_;
    reactive::IntSubject nav_cursor_subject_;
    reactive::IntSubject deploy_state_subject_;
    reactive::BoolSubject bold_text_subject_;
    reactive::BoolSubject info_visible_subject_;
    reactive::BoolSubject quit_requested_subject_;
};

} // namespace viewmodel
