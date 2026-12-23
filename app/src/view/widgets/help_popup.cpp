/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "help_popup.h"

#include "board.h"
#include "ui_const.h"

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "base_model.h"
#include "theme.h"

#include <array>
#include <cstddef>

namespace view::widgets {
namespace {

struct HelpRow {
    const char* key;
    const char* action;
};

// One table per page, because help that lists another page's keys is worse
// than no help at all. The Cable table used to read "Decrease / Increase",
// inherited from the counter app this was scaffolded from, which described a
// screen that has never existed here.
//
// Five rows fit the panel at the normal pitch and six packed tighter (see
// update_rows); the page key and the shared keys live in the footer rather
// than being repeated in every table.

constexpr std::array<HelpRow, 5> kStatusRows = {{
    {"ARROWS", "Move the highlight"},
    {"ENTER", "Use the lit icon"},
    {"TAB", "Next page"},
    {"H", "This help, on any page"},
    {"HOLD ESC", "Exit the app"},
}};

constexpr std::array<HelpRow, 5> kCableRows = {{
    {"UP / DOWN", "Move the cursor"},
    {"SPACE", "Toggle a function"},
    {"ENTER", "Deploy (asks first)"},
    {"D", "Mass-storage disk image"},
    {"L", "Load a stored USB preset"},
}};

// The last row is the one thing a payload needs that no key gives it: the
// device must face the target. With USB-SW on HUB a job "starts" and types nothing.
constexpr std::array<HelpRow, 6> kPayloadsRows = {{
    {"UP / DOWN", "Move the cursor"},
    {"I", "Inspect what it does"},
    {"ENTER", "Run it (asks first)"},
    {"S", "Stop everything"},
    {"Y / N", "Answer the question"},
    {"USB", "USB-SW left, right USB-C"},
}};

constexpr std::array<HelpRow, 5> kLoadoutsRows = {{
    {"UP / DOWN", "Move the cursor"},
    {"ENTER", "Apply the loadout"},
    {"B", "Apply it at boot"},
    {"DEL", "Delete it (asks first)"},
    {"Y / N", "Answer the question"},
}};

constexpr std::array<HelpRow, 5> kJobsRows = {{
    {"UP / DOWN", "Pick a trigger-action set"},
    {"ENTER", "Apply it (asks first)"},
    {"DEL", "Delete it (asks first)"},
    {"S", "Stop all running jobs"},
    {"Y / N", "Answer the question"},
}};

constexpr std::array<HelpRow, 4> kSystemRows = {{
    {"UP / DOWN", "Move the cursor"},
    {"ENTER", "Do the selected action"},
    {"Y / N", "Answer the question"},
    {"", "Auto-start toggles instantly"},
}};

constexpr std::array<HelpRow, 6> kNetworkRows = {{
    // Short enough for one line: at 32 characters it wrapped, and in the
    // packed six-row layout the second line ran into the title.
    {"Q", "Join QR and Wi-Fi password"},
    {"UP / DOWN", "Pick a config"},
    {"ENTER", "Apply it (asks first)"},
    {"DEL", "Delete it (asks first)"},
    {"E", "Switch WiFi / Ethernet"},
    {"Y / N", "Answer the question"},
}};

constexpr std::array<HelpRow, 5> kBluetoothRows = {{
    {"UP / DOWN", "Pick a stored config"},
    {"ENTER", "Apply it (asks first)"},
    {"DEL", "Delete it (asks first)"},
    {"Y / N", "Answer the question"},
    {"", "Save new ones in the web console"},
}};

static_assert(kStatusRows.size() <= HelpPopup::kMaxRows && kCableRows.size() <= HelpPopup::kMaxRows &&
              kPayloadsRows.size() <= HelpPopup::kMaxRows && kLoadoutsRows.size() <= HelpPopup::kMaxRows &&
              kJobsRows.size() <= HelpPopup::kMaxRows && kSystemRows.size() <= HelpPopup::kMaxRows &&
              kNetworkRows.size() <= HelpPopup::kMaxRows && kBluetoothRows.size() <= HelpPopup::kMaxRows,
              "a help table has more rows than the popup can hold");

// The row box: five 16 px rows with a 1 px gap fill its 88 px. A six-row
// table packs to 15 px rows with no gap and starts 2 px higher, which still
// ends above the footer; five-row pages keep their tuned layout exactly.
constexpr int kRowsTop = 35, kRowsHeight = 88, kRowH = 16, kRowGap = 1;
constexpr int kTightTop = 33, kTightHeight = 92, kTightRowH = 15;
static_assert(kTightRowH * static_cast<int>(HelpPopup::kMaxRows) <= kTightHeight,
              "six packed rows must fit the box");

// What the badge calls each page, and which table it draws.
struct PageHelp {
    const char* badge;
    const HelpRow* rows;
    std::size_t count;
};

PageHelp help_for(model::AppPage page) {
    switch (page) {
        case model::AppPage::Cable:
            return {"CABLE", kCableRows.data(), kCableRows.size()};
        case model::AppPage::Payloads:
            return {"PAYLOADS", kPayloadsRows.data(), kPayloadsRows.size()};
        case model::AppPage::Loadouts:
            return {"LOADOUTS", kLoadoutsRows.data(), kLoadoutsRows.size()};
        case model::AppPage::Jobs:
            return {"JOBS", kJobsRows.data(), kJobsRows.size()};
        case model::AppPage::System:
            return {"SYSTEM", kSystemRows.data(), kSystemRows.size()};
        case model::AppPage::Network:
            return {"NETWORK", kNetworkRows.data(), kNetworkRows.size()};
        case model::AppPage::Bluetooth:
            return {"BLUETOOTH", kBluetoothRows.data(), kBluetoothRows.size()};
        case model::AppPage::Status:
        default:
            return {"STATUS", kStatusRows.data(), kStatusRows.size()};
    }
}

} // namespace

HelpPopup::HelpPopup(lv_obj_t* parent,
                     viewmodel::BaseViewModel& view_model,
                     app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

void HelpPopup::build() {
    if (core_obj_ || !parent_) {
        return;
    }

    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(core_obj_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(core_obj_, LV_OPA_50, 0);
    lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(core_obj_, backdrop_clicked_cb, LV_EVENT_CLICKED, this);

    panel_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(panel_);
    lv_obj_set_size(panel_, 292, 146);
    lv_obj_center(panel_);
    lv_obj_set_style_radius(panel_, 4, 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel_, 1, 0);
    lv_obj_set_style_shadow_width(panel_, 14, 0);
    lv_obj_set_style_shadow_opa(panel_, LV_OPA_20, 0);
    lv_obj_set_style_pad_all(panel_, 0, 0);
    lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel_, LV_OBJ_FLAG_CLICKABLE);

    title_ = lv_label_create(panel_);
    lv_label_set_text(title_, "Keyboard help");
    auto* title_font = assets_.load_display_font(metric::kTextHeading);
    lv_obj_set_style_text_font(title_, title_font ? title_font : &lv_font_montserrat_14, 0);
    lv_obj_align(title_, LV_ALIGN_TOP_LEFT, 12, 6);

    page_badge_ = lv_label_create(panel_);
    auto* badge_font = assets_.load_standard_font(11);
    lv_obj_set_style_text_font(page_badge_, badge_font ? badge_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_radius(page_badge_, 3, 0);
    lv_obj_set_style_pad_hor(page_badge_, 6, 0);
    lv_obj_set_style_pad_ver(page_badge_, 2, 0);
    lv_obj_align(page_badge_, LV_ALIGN_TOP_RIGHT, -10, 7);

    auto* rows = lv_obj_create(panel_);
    rows_box_ = rows;
    lv_obj_remove_style_all(rows);
    lv_obj_set_size(rows, 268, kRowsHeight);
    lv_obj_align(rows, LV_ALIGN_TOP_MID, 0, kRowsTop);
    lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rows, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(rows, kRowGap, 0);
    lv_obj_clear_flag(rows, LV_OBJ_FLAG_SCROLLABLE);

    auto* key_font = assets_.load_standard_font(11);
    auto* action_font = assets_.load_standard_font(12, app::StandardFontWeight::Regular);
    for (auto& widgets : rows_) {
        widgets.row = lv_obj_create(rows);
        lv_obj_remove_style_all(widgets.row);
        lv_obj_set_size(widgets.row, LV_PCT(100), kRowH);
        lv_obj_clear_flag(widgets.row, LV_OBJ_FLAG_SCROLLABLE);

        // The key is drawn as a keycap, sized to its legend.
        widgets.key = lv_label_create(widgets.row);
        lv_obj_set_width(widgets.key, LV_SIZE_CONTENT);
        lv_obj_set_style_text_font(widgets.key, key_font ? key_font : &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_align(widgets.key, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(widgets.key, LV_ALIGN_LEFT_MID, 0, 0);

        widgets.action = lv_label_create(widgets.row);
        lv_obj_set_width(widgets.action, 176);
        lv_obj_set_style_text_font(widgets.action,
                                   action_font ? action_font : &lv_font_montserrat_12,
                                   0);
        lv_obj_align(widgets.action, LV_ALIGN_RIGHT_MID, 0, 0);
    }

    footer_ = lv_label_create(panel_);
    lv_label_set_text(footer_, "Arrows are F Z X C, no Fn needed     H / ESC  close");
    lv_label_set_long_mode(footer_, LV_LABEL_LONG_CLIP);
    auto* footer_font = assets_.load_standard_font(10);
    lv_obj_set_style_text_font(footer_, footer_font ? footer_font : &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_align(footer_, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_size(footer_, LV_SIZE_CONTENT, 12);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_LEFT, 12, -7);

    lv_subject_add_observer_obj(view_model_.dark_mode_subject(),
                                theme_observer_cb,
                                core_obj_,
                                this);
    apply_theme();
    hide();
}

void HelpPopup::show(model::AppPage page) {
    if (!core_obj_) {
        build();
    }
    if (!core_obj_) {
        return;
    }
    update_rows(page);
    apply_theme();
    lv_obj_move_foreground(core_obj_);
    lv_obj_remove_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void HelpPopup::hide() {
    if (core_obj_ && lv_obj_is_valid(core_obj_)) {
        lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
    }
}

bool HelpPopup::visible() const {
    return core_obj_ && lv_obj_is_valid(core_obj_) &&
           !lv_obj_has_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void HelpPopup::update_rows(model::AppPage page) {
    const PageHelp help = help_for(page);
    lv_label_set_text(page_badge_, help.badge);
    const bool tight = help.count > 5;
    if (rows_box_) {
        lv_obj_set_height(rows_box_, tight ? kTightHeight : kRowsHeight);
        lv_obj_align(rows_box_, LV_ALIGN_TOP_MID, 0, tight ? kTightTop : kRowsTop);
        lv_obj_set_style_pad_row(rows_box_, tight ? 0 : kRowGap, 0);
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (i >= help.count) {
            lv_obj_add_flag(rows_[i].row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(rows_[i].row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(rows_[i].row, tight ? kTightRowH : kRowH);
        lv_label_set_text(rows_[i].key, help.rows[i].key);
        lv_label_set_text(rows_[i].action, help.rows[i].action);
    }
}

void HelpPopup::apply_theme() {
    if (!panel_) {
        return;
    }
    const auto colors = view::palette(view_model_.is_dark_mode());
    lv_obj_set_style_bg_color(panel_, colors.surface, 0);
    lv_obj_set_style_border_color(panel_, colors.border, 0);
    lv_obj_set_style_shadow_color(panel_, lv_color_black(), 0);
    lv_obj_set_style_text_color(title_, colors.text, 0);
    lv_obj_set_style_bg_color(page_badge_, colors.brass, 0);
    lv_obj_set_style_bg_opa(page_badge_, LV_OPA_20, 0);
    lv_obj_set_style_text_color(page_badge_, colors.brass, 0);
    lv_obj_set_style_text_color(footer_, colors.text_disabled, 0);
    const view::board::Type type = view::board::type(assets_);
    for (auto& row : rows_) {
        view::board::style_keycap(row.key, type, colors);
        lv_obj_set_style_text_color(row.action, colors.text, 0);
    }
}

void HelpPopup::backdrop_clicked_cb(lv_event_t* event) {
    auto* popup = static_cast<HelpPopup*>(lv_event_get_user_data(event));
    if (popup && lv_event_get_target(event) == popup->core_obj_) {
        popup->hide();
    }
}

void HelpPopup::theme_observer_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* popup = static_cast<HelpPopup*>(lv_observer_get_user_data(observer));
    if (popup) {
        popup->apply_theme();
    }
}

} // namespace view::widgets
