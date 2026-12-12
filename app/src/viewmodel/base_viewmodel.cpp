/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "base_viewmodel.h"

#include <string>

namespace viewmodel {
namespace {

int page_to_int(model::AppPage page) {
    return static_cast<int>(page);
}

// The titlebar used to read "P4wnP1" on every page, so once you left the home
// row nothing on screen told you which of the six pages you were on -- or that
// there were six. The name plus "n/6" is the whole wayfinding: where you are,
// how many there are, and (with the Tab hint) that more exist.
// The page's name only: where it sits among the eight is the rank beside it
// in the title bar (docs/UI.md), so "2/8" is no longer spelled out.
std::string page_title(model::AppPage page) {
    switch (page) {
        case model::AppPage::Status:    return "P4wnP1";
        case model::AppPage::Cable:     return "Cable";
        case model::AppPage::Payloads:  return "Payloads";
        case model::AppPage::Loadouts:  return "Loadouts";
        case model::AppPage::Jobs:      return "Jobs";
        case model::AppPage::Network:   return "Network";
        case model::AppPage::Bluetooth: return "Bluetooth";
        case model::AppPage::System:    return "System";
    }
    return "P4wnP1";
}

// The Status screen's action row: Exit, Bold, Theme, Info, Enter-app. The
// cursor starts on the last one (Enter-app) because getting into the tools is
// the first thing the operator wants, and because defaulting onto Exit would
// put the highlight on the one action that throws work away.
constexpr int32_t kHomeIconCount = 5;
constexpr int32_t kHomeDefaultCursor = 4;

} // namespace

BaseViewModel::BaseViewModel()
    : title_subject_(page_title(model_.current_page()).c_str()),
      greeting_subject_(model_.greeting()),
      dark_mode_subject_(model_.dark_mode()),
      current_page_subject_(page_to_int(model_.current_page())),
      gadget_mask_subject_(0b000011),
      gadget_cursor_subject_(0),
      nav_cursor_subject_(kHomeDefaultCursor),
      deploy_state_subject_(0),
      bold_text_subject_(false),
      info_visible_subject_(false),
      quit_requested_subject_(false) {}

BaseViewModel::~BaseViewModel() = default;

lv_subject_t* BaseViewModel::title_subject() {
    return title_subject_.native();
}

lv_subject_t* BaseViewModel::greeting_subject() {
    return greeting_subject_.native();
}

lv_subject_t* BaseViewModel::dark_mode_subject() {
    return dark_mode_subject_.native();
}

lv_subject_t* BaseViewModel::current_page_subject() {
    return current_page_subject_.native();
}

lv_subject_t* BaseViewModel::gadget_mask_subject() {
    return gadget_mask_subject_.native();
}

lv_subject_t* BaseViewModel::gadget_cursor_subject() {
    return gadget_cursor_subject_.native();
}

lv_subject_t* BaseViewModel::nav_cursor_subject() {
    return nav_cursor_subject_.native();
}

int32_t BaseViewModel::nav_cursor() const {
    return nav_cursor_subject_.value();
}

void BaseViewModel::move_nav_cursor(int delta) {
    int32_t next = (nav_cursor_subject_.value() + delta) % kHomeIconCount;
    if (next < 0) {
        next += kHomeIconCount;
    }
    nav_cursor_subject_.set(next);
}

void BaseViewModel::activate_nav(int32_t index) {
    // Same five actions the on-screen icons fire when clicked in the desktop
    // simulator -- routed here so the key path and the pointer path cannot
    // drift apart.
    switch (index) {
        case 0:
            request_quit();
            break;
        case 1:
            toggle_bold_text();
            break;
        case 2:
            toggle_dark_mode();
            break;
        case 3:
            toggle_info();
            break;
        case 4:
            toggle_page();
            break;
        default:
            break;
    }
}

lv_subject_t* BaseViewModel::deploy_state_subject() {
    return deploy_state_subject_.native();
}

int32_t BaseViewModel::deploy_state() const {
    return deploy_state_subject_.value();
}

void BaseViewModel::set_deploy_state(int32_t state) {
    deploy_state_subject_.set(state);
}

void BaseViewModel::notify_deploy_state() {
    deploy_state_subject_.notify();
}

lv_subject_t* BaseViewModel::bold_text_subject() {
    return bold_text_subject_.native();
}

lv_subject_t* BaseViewModel::info_visible_subject() {
    return info_visible_subject_.native();
}

lv_subject_t* BaseViewModel::quit_requested_subject() {
    return quit_requested_subject_.native();
}

bool BaseViewModel::is_dark_mode() const {
    return model_.dark_mode();
}

void BaseViewModel::set_dark_mode(bool enabled) {
    model_.set_dark_mode(enabled);
    publish_all();
}

void BaseViewModel::toggle_dark_mode() {
    model_.toggle_dark_mode();
    publish_all();
}

model::AppPage BaseViewModel::current_page() const {
    return model_.current_page();
}

void BaseViewModel::enter_page(model::AppPage page) {
    model_.set_current_page(page);

    // The cursor and the confirm band are shared by every list screen, so
    // arriving at a new page has to reset both.
    //
    // Leaving the band armed is the dangerous one: "Delete airgap?" armed on
    // Loadouts would still be on screen after a page change, now sitting over
    // the System screen where Y means reboot. Leaving the cursor is merely
    // wrong -- row 4 of a five-row payload list is row 4 of a three-row
    // System screen -- but it is wrong in a way that puts the highlight on
    // something the operator did not choose.
    gadget_cursor_subject_.set(0);
    nav_cursor_subject_.set(kHomeDefaultCursor);
    deploy_state_subject_.set(0);

    publish_all();
}

void BaseViewModel::show_status_page() {
    enter_page(model::AppPage::Status);
}

void BaseViewModel::show_cable_page() {
    enter_page(model::AppPage::Cable);
}

void BaseViewModel::show_payloads_page() {
    enter_page(model::AppPage::Payloads);
}

void BaseViewModel::show_loadouts_page() {
    enter_page(model::AppPage::Loadouts);
}

void BaseViewModel::show_jobs_page() {
    enter_page(model::AppPage::Jobs);
}

void BaseViewModel::show_system_page() {
    enter_page(model::AppPage::System);
}

void BaseViewModel::toggle_page() {
    model_.toggle_page();
    enter_page(model_.current_page());
}

void BaseViewModel::toggle_selected_gadget(int bit_count) {
    const int32_t cursor = gadget_cursor_subject_.value();
    if (cursor < 0 || cursor >= bit_count) {
        return;
    }
    gadget_mask_subject_.set(gadget_mask_subject_.value() ^ (1 << cursor));
}

void BaseViewModel::set_gadget_mask(int32_t mask) {
    gadget_mask_subject_.set(mask);
}

int32_t BaseViewModel::gadget_mask() const {
    return gadget_mask_subject_.value();
}

int32_t BaseViewModel::gadget_cursor() const {
    return gadget_cursor_subject_.value();
}

void BaseViewModel::move_gadget_cursor(int delta, int row_count) {
    if (row_count <= 0) {
        return;
    }
    int32_t next = (gadget_cursor_subject_.value() + delta) % row_count;
    if (next < 0) {
        next += row_count;
    }
    gadget_cursor_subject_.set(next);
}

void BaseViewModel::set_gadget_cursor(int32_t index) {
    gadget_cursor_subject_.set(index < 0 ? 0 : index);
}

void BaseViewModel::toggle_bold_text() {
    bold_text_subject_.toggle();
}

void BaseViewModel::toggle_info() {
    info_visible_subject_.toggle();
}

void BaseViewModel::request_quit() {
    quit_requested_subject_.set(true);
}

// The title is deliberately NOT set here, though the page just changed.
//
// Building a screen is deferred to an lv_async_call so that a burst of Tabs
// collapses into one build (ScreenManager::request_page). The title label,
// observing its subject, had no such delay -- so between the key and the
// build the header named the page you were going to while the rows and the
// key hints below it still belonged to the page you had left. On a tool that
// types into someone else's machine that is worse than ugly: the keys are
// dispatched on the NEW page, so Enter did the thing the screen was not
// showing. The title now waits for the screen it names.
void BaseViewModel::publish_loaded_page_title(model::AppPage page) {
    title_subject_.set(page_title(page).c_str());
}

void BaseViewModel::publish_all() {
    greeting_subject_.set(model_.greeting());
    dark_mode_subject_.set(model_.dark_mode());
    current_page_subject_.set(page_to_int(model_.current_page()));
}

} // namespace viewmodel
