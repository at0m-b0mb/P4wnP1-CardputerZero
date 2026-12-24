/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "navbar.h"

#include "cable_screen.h"

#include "asset_manager.h"
#include "board.h"
#include "bindings.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

namespace view::widgets {
namespace {

struct IconSpec {
    const char* text;
    lv_event_cb_t click_cb;
};

constexpr std::array<int32_t, 5> kNavButtonXOffsets = {30, 17, 2, -15, -30};

struct ShortcutSpec {
    const char* key;
    const char* action;
};

// Every sub-page ends its hint row with "Tab Next": it is the one key that
// walks to the next page, and without it on screen the operator has no cue
// that the pages past this one exist. "Back" (ESC) and "Tab" are the shared
// navigation; the middle keys are what the page itself does.
//
// "Deploy" is named rather than implied because it re-enumerates the USB
// connection to the attached host -- not a change to discover by pressing
// something.
constexpr std::array<ShortcutSpec, 4> kCableShortcuts = {{
    {"Esc", "Back"},
    {"Space", "Toggle"},
    {"Enter", "Deploy"},
    {"Tab", "Next"},
}};

// "Run" is named, not implied: it types into whatever is plugged in.
// I, R, / surface the Payload Studio features; S stays in the help popup.
constexpr std::array<ShortcutSpec, 6> kPayloadShortcuts = {{
    {"Esc", ""},
    {"I", "Inspect"},
    {"R", "Rehearse"},
    {"/", "Filter"},
    {"Enter", "Run"},
    {"Tab", ""},
}};

// "Apply" rather than "Deploy": a loadout changes USB *and* networking at
// once, so the word should not suggest it only touches the cable. "Boot"
// (pin-to-startup) stays in the keyboard-help popup; the bar keeps the two
// most-used actions plus the shared navigation.
constexpr std::array<ShortcutSpec, 4> kLoadoutShortcuts = {{
    {"Esc", "Back"},
    {"Enter", "Apply"},
    {"Del", "Delete"},
    {"Tab", "Next"},
}};

// S first: stopping whatever is typing into the host is THE action of this
// page, and the bar used to omit it entirely (it was a copy of the Loadouts
// set). Del-to-delete a stored trigger set stays in the help popup.
//
// Enter is NOT on the bar, though it does apply a stored set. Applying one is
// gated on no job running (app.cpp), and that is exactly when the operator is
// most likely to be looking at this page -- so the bar would have advertised a
// key that silently does nothing for as long as anything is typing. S is safe
// to show in either state: with nothing running it still answers, truthfully,
// that nothing is typing now. Enter and Del both stay in the help popup.
constexpr std::array<ShortcutSpec, 3> kJobShortcuts = {{
    {"Esc", "Back"},
    {"S", "Stop all"},
    {"Tab", "Next"},
}};

// Bluetooth had no set at all, so its bar fell through to the Status page's
// icon row -- the one page whose keys the operator was given no hint for.
constexpr std::array<ShortcutSpec, 4> kBluetoothShortcuts = {{
    {"Esc", "Back"},
    {"Enter", "Deploy"},
    {"Del", "Delete"},
    {"Tab", "Next"},
}};

constexpr std::array<ShortcutSpec, 3> kSystemShortcuts = {{
    {"Esc", "Back"},
    {"Enter", "Select"},
    {"Tab", "Next page"},
}};

// Network page: Wi-Fi or Ethernet view, toggled by E. Enter applies, Del
// deletes, same confirm band on both. When the AP is up, Enter means
// "turn AP off and go back".
// Q (the join card) replaces Del on the bar: how to let a phone in is what a
// new owner looks for here, and Del stays in the help popup.
constexpr std::array<ShortcutSpec, 4> kNetworkShortcuts = {{
    {"Esc", "Back"},
    {"Enter", "Apply"},
    {"Q", "Join QR"},
    {"E", "Wi-Fi/Eth"},
}};

// The hint bar replaces the icon row on every page that has keys worth
// hinting -- which is every page except Status, where the icons ARE the
// content. The count travels with the pointer so a page can hint three keys
// or four without the row stretching empty slots.
struct ShortcutSet {
    const ShortcutSpec* specs;
    std::size_t count;
};

ShortcutSet shortcuts_for(model::AppPage page) {
    switch (page) {
        case model::AppPage::Cable:    return {kCableShortcuts.data(), kCableShortcuts.size()};
        case model::AppPage::Payloads: return {kPayloadShortcuts.data(), kPayloadShortcuts.size()};
        case model::AppPage::Loadouts: return {kLoadoutShortcuts.data(), kLoadoutShortcuts.size()};
        case model::AppPage::Jobs:     return {kJobShortcuts.data(), kJobShortcuts.size()};
        case model::AppPage::System:   return {kSystemShortcuts.data(), kSystemShortcuts.size()};
        case model::AppPage::Network:  return {kNetworkShortcuts.data(), kNetworkShortcuts.size()};
        case model::AppPage::Bluetooth: return {kBluetoothShortcuts.data(), kBluetoothShortcuts.size()};
        case model::AppPage::Status:
        default:                       return {nullptr, 0};
    }
}

} // namespace

NavBar::NavBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

NavBar::~NavBar() {
    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        if (icon_buttons_[i]) {
            platform::unregister_nav_button(i, icon_buttons_[i]->root());
        }
    }

    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
    if (theme_observer_) {
        lv_observer_remove(theme_observer_);
        theme_observer_ = nullptr;
    }
    if (nav_cursor_observer_) {
        lv_observer_remove(nav_cursor_observer_);
        nav_cursor_observer_ = nullptr;
    }
}

void NavBar::build() {
    if (core_obj_) {
        return;
    }

    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, LV_PCT(100), kNavBarHeight);
    lv_obj_align(core_obj_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(core_obj_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(core_obj_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(core_obj_, 8, 0);
    lv_obj_set_style_pad_right(core_obj_, 8, 0);
    reactive::bind_theme(core_obj_, view_model_.dark_mode_subject(), reactive::ThemeRole::Bar);

    create_icon_buttons();
    create_shortcut_hints();
    page_observer_ = reactive::observe_obj(core_obj_, view_model_.current_page_subject(), update_icons_cb, this);
    theme_observer_ = reactive::observe_obj(core_obj_, view_model_.dark_mode_subject(), update_icons_cb, this);
    nav_cursor_observer_ = reactive::observe_obj(core_obj_, view_model_.nav_cursor_subject(), update_focus_cb, this);
    update_icon_buttons();
}

void NavBar::create_shortcut_hints() {
    shortcut_bar_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(shortcut_bar_);
    lv_obj_set_size(shortcut_bar_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(shortcut_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(shortcut_bar_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(shortcut_bar_, 10, 0);
    lv_obj_clear_flag(shortcut_bar_, LV_OBJ_FLAG_SCROLLABLE);

    // 13, not 14: the Cable row carries four hints (Back, Toggle, Deploy,
    // Next) and at 14 the Noto Sans CJK glyphs overrun the 300px usable width
    // and clip. One pixel down buys the margin and reads the same.
    ShortcutSet set = shortcuts_for(view_model_.current_page());
    if (!set.specs) {
        // Status shows icons, not hints; build the widest set so the bar
        // object exists, then keep it hidden.
        set = {kCableShortcuts.data(), kCableShortcuts.size()};
    }

    // MEASURED, not assumed. Space-between leaves NO gap once the hints are
    // wider than the bar, and they then print as one run ("ESC BackSpace
    // ToggleEnter Deploy..."). The caps are a fixed size; the words take the
    // largest size that leaves every hint at least kMinGap apart, measured
    // with the font actually loaded.
    constexpr int kBarWidth = 320 - 2 * 10; // screen minus the bar's padding
    constexpr int kMinGap = 8;
    constexpr int kItemGap = 4;             // cap -> word, pad_column below
    constexpr int kCapPad = 2 * 4 + 2;      // the cap's padding and edge
    const auto width_of = [](const char* text, const lv_font_t* font) {
        lv_point_t size;
        lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        return static_cast<int>(size.x);
    };
    const view::board::Type type = view::board::type(assets_);
    const lv_font_t* key_font = type.key;
    const lv_font_t* text_font = nullptr;
    const int cap_min = lv_font_get_line_height(key_font) + 3;
    for (int px = 12; px >= 10; --px) {
        text_font = assets_.load_standard_font(px, app::StandardFontWeight::Regular);
        if (!text_font) {
            text_font = &lv_font_montserrat_12;
        }
        int needed = 0;
        for (size_t i = 0; i < set.count; ++i) {
            const int cap = width_of(set.specs[i].key, key_font) + kCapPad;
            needed += (cap < cap_min ? cap_min : cap) + kItemGap +
                      width_of(set.specs[i].action, text_font);
        }
        needed += kMinGap * static_cast<int>(set.count > 0 ? set.count - 1 : 0);
        if (needed <= kBarWidth) {
            break;
        }
    }
    lv_obj_set_style_pad_column(shortcut_bar_, kMinGap, 0);
    for (size_t index = 0; index < set.count && index < shortcut_key_labels_.size(); ++index) {
        const auto& shortcut = set.specs[index];
        auto* item = lv_obj_create(shortcut_bar_);
        lv_obj_remove_style_all(item);
        lv_obj_set_size(item, LV_SIZE_CONTENT, LV_PCT(100));
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(item, kItemGap, 0);
        lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);

        auto* key = lv_label_create(item);
        lv_label_set_text(key, shortcut.key);
        view::board::style_keycap(key, type, view::palette(view_model_.is_dark_mode()));
        shortcut_key_labels_[index] = key;

        auto* label = lv_label_create(item);
        lv_label_set_text(label, shortcut.action);
        lv_obj_set_style_text_font(label, text_font, 0);
        reactive::bind_theme(label, view_model_.dark_mode_subject(), reactive::ThemeRole::Text);
    }
}

void NavBar::create_icon_buttons() {
    const auto light_color = view::palette(false).text;
    const auto dark_color = view::palette(true).text;
    icon_font_ = assets_.load_font("Phosphor-Fill.ttf", 22);

    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        icon_buttons_[i] = std::make_unique<IconButton>(core_obj_,
                                                        view_model_,
                                                        32,
                                                        24,
                                                        "",
                                                        icon_font_ ? icon_font_ : &lv_font_montserrat_14,
                                                        light_color,
                                                        dark_color,
                                                        nullptr,
                                                        &view_model_,
                                                        true);
        icon_buttons_[i]->build();
        lv_obj_set_style_translate_x(icon_buttons_[i]->root(), kNavButtonXOffsets[i], 0);
        platform::register_nav_button(i, icon_buttons_[i]->root());
    }
}

void NavBar::update_icon_buttons() {
    const bool shows_shortcuts = shortcuts_for(view_model_.current_page()).specs != nullptr;
    const bool is_dark_mode = view_model_.is_dark_mode();
    const auto colors = view::palette(is_dark_mode);
    const char* theme_icon = is_dark_mode ? ICON_SUN : ICON_MOON;
    /* nav bar icons showed on status screen */
    const std::array<IconSpec, 5> status_icons = {{
        {ICON_SIGN_OUT, request_quit_cb},
        {ICON_TEXT_BOLD, toggle_bold_text_cb},
        {theme_icon, toggle_theme_cb},
        {ICON_INFO, show_info_cb},
        {ICON_SQUARE_ARROW_RIGHT, toggle_page_cb},
    }};
    /* Hidden action targets for the shortcut keys shown on the cable screen. */
    const std::array<IconSpec, 5> cable_icons = {{
        {"", nullptr},
        {"", gadget_prev_cb},
        {"", nullptr},
        {"", gadget_next_cb},
        {"", toggle_page_cb},
    }};

    platform::set_nav_shortcut_mode(shows_shortcuts);
    const view::board::Type type = view::board::type(assets_);
    for (auto* key_label : shortcut_key_labels_) {
        if (key_label) {
            view::board::style_keycap(key_label, type, colors);
        }
    }
    // Only the top edge: the bar is the foot of the page, not a box.
    lv_obj_set_style_border_side(core_obj_, LV_BORDER_SIDE_TOP, 0);
    if (shortcut_bar_) {
        if (shows_shortcuts) {
            lv_obj_remove_flag(shortcut_bar_, LV_OBJ_FLAG_HIDDEN);
        }
        else {
            lv_obj_add_flag(shortcut_bar_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    const auto& icons = (shows_shortcuts) ? cable_icons : status_icons;
    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        auto& button = icon_buttons_[i];
        if (!button) {
            continue;
        }

        button->set_text(icons[i].text);
        if (button->root()) {
            if (shows_shortcuts) {
                lv_obj_add_flag(button->root(), LV_OBJ_FLAG_HIDDEN);
            }
            else {
                lv_obj_remove_flag(button->root(), LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_remove_event_cb(button->root(), toggle_theme_cb);
            lv_obj_remove_event_cb(button->root(), toggle_page_cb);
            lv_obj_remove_event_cb(button->root(), toggle_bold_text_cb);
            lv_obj_remove_event_cb(button->root(), gadget_next_cb);
            lv_obj_remove_event_cb(button->root(), gadget_prev_cb);
            lv_obj_remove_event_cb(button->root(), show_info_cb);
            lv_obj_remove_event_cb(button->root(), request_quit_cb);
            if (icons[i].click_cb) {
                lv_obj_add_event_cb(button->root(), icons[i].click_cb, LV_EVENT_CLICKED, &view_model_);
                button->set_enabled(true);
            }
            else {
                button->set_enabled(false);
            }
        }
    }

    update_nav_focus();
}

void NavBar::update_nav_focus() {
    const bool shows_shortcuts = shortcuts_for(view_model_.current_page()).specs != nullptr;
    const auto colors = view::palette(view_model_.is_dark_mode());
    const int32_t cursor = view_model_.nav_cursor();

    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        auto& button = icon_buttons_[i];
        if (!button || !button->root()) {
            continue;
        }

        auto* root = button->root();
        // Only the home row gets a focus ring; on the sub-pages these icons
        // are hidden and the cursor lives on the page content instead.
        const bool focused = !shows_shortcuts && static_cast<int32_t>(i) == cursor;
        if (focused) {
            lv_obj_set_style_border_color(root, colors.brass, 0);
            lv_obj_set_style_border_width(root, 2, 0);
            lv_obj_set_style_border_opa(root, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(root, 4, 0);
        }
        else {
            lv_obj_set_style_border_width(root, 0, 0);
        }
    }
}

void NavBar::update_focus_cb(lv_observer_t* observer, lv_subject_t* subject) {
    LV_UNUSED(subject);

    auto* nav_bar = static_cast<NavBar*>(lv_observer_get_user_data(observer));
    if (nav_bar) {
        nav_bar->update_nav_focus();
    }
}

void NavBar::toggle_theme_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->toggle_dark_mode();
    }
}

void NavBar::toggle_page_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->toggle_page();
    }
}

void NavBar::toggle_bold_text_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->toggle_bold_text();
    }
}

void NavBar::gadget_next_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->move_gadget_cursor(1, screen::kGadgetRows);
    }
}

void NavBar::gadget_prev_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->move_gadget_cursor(-1, screen::kGadgetRows);
    }
}

void NavBar::show_info_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->toggle_info();
    }
}

void NavBar::request_quit_cb(lv_event_t* event) {
    auto* view_model = static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
    if (view_model) {
        view_model->request_quit();
    }
}

void NavBar::update_icons_cb(lv_observer_t* observer, lv_subject_t* subject) {
    LV_UNUSED(subject);

    auto* nav_bar = static_cast<NavBar*>(lv_observer_get_user_data(observer));
    if (nav_bar) {
        nav_bar->update_icon_buttons();
    }
}

} // namespace view::widgets
