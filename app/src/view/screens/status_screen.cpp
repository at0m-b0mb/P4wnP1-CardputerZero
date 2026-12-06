/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "status_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "reach.h"
#include "redact.h"
#include "rpc_client.h"
#include "token_source.h"
#include "usb_link.h"
#include "theme.h"
#include "ui_const.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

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

std::string endpoint_label() {
    std::string base = api_base();
    const std::string scheme = "http://";
    if (base.rfind(scheme, 0) == 0) {
        base.erase(0, scheme.size());
    }
    return base;
}

std::int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Last known reading, kept across screen rebuilds so switching pages does not
// throw away what we were told.
service::StatusSnapshot g_snapshot;
bool g_ever_reached = false;
bool g_last_attempt_ok = false;
std::int64_t g_last_ok_ms = 0;

// Labels "Address" and "Target" fit in 64 px at 12 px; 84 wasted the room a
// value needs ("usb 172.16.0.1   wlan 192.168.1.23").
constexpr int kValueColumn = 64;

void age_text(char* buf, std::size_t n, int age_ms) {
    const int s = age_ms / 1000;
    if (s < 60) {
        std::snprintf(buf, n, "%ds ago", s);
    }
    else {
        std::snprintf(buf, n, "%dm ago", s / 60);
    }
}

} // namespace

StatusScreen::StatusScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

StatusScreen::~StatusScreen() {
    // The screen outlives nothing: if the timer did, it would fire against a
    // destroyed object the next time the page changed.
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
    if (link_timer_) {
        lv_timer_delete(link_timer_);
        link_timer_ = nullptr;
    }
}

void StatusScreen::poll_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<StatusScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void StatusScreen::link_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<StatusScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->refresh_link();
    }
}

// Rewrites the Target row when the link changes between service polls: a
// pulled cable shows within a quarter of a second instead of never, and a
// plugged-in one instead of up to five seconds later.
void StatusScreen::refresh_link() {
    if (!target_value_ || !lv_obj_is_valid(target_value_)) {
        return;
    }
    const service::UsbLink link = service::read_usb_link();
    if (static_cast<int>(link) == shown_link_) {
        return;
    }
    shown_link_ = static_cast<int>(link);
    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const view::ThemePalette p = view::palette(dark);
    lv_label_set_text(target_value_, service::usb_link_action(link));
    lv_obj_set_style_text_color(target_value_,
                                link == service::UsbLink::Connected ? p.success : p.warning, 0);
}

void StatusScreen::poll() {
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1200);
    const service::StatusSnapshot fresh = client.fetch_status();

    // "Answered" means at least one of the five reads came back. A device
    // whose Wi-Fi subsystem is unavailable still counts as reachable.
    const bool answered = fresh.usb_ok || fresh.net_ok || fresh.wifi_ok || fresh.jobs_ok;
    g_last_attempt_ok = answered;
    if (answered) {
        g_snapshot = fresh;
        g_ever_reached = true;
        g_last_ok_ms = now_ms();
    }
    render();
}

void StatusScreen::build_content(lv_obj_t* content) {
    content_ = content;
    lv_subject_add_observer_obj(view_model().nav_cursor_subject(), nav_cursor_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), theme_changed, content, this);
    poll();
    poll_timer_ = lv_timer_create(poll_timer_cb, kStatusPollMs, this);
    link_timer_ = lv_timer_create(link_timer_cb, service::kUsbLinkPollMs, this);
}

void StatusScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);
    hint_ = nullptr;
    target_value_ = nullptr;

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const service::Freshness fresh = service::assess(
        g_ever_reached, g_last_ok_ms, g_last_attempt_ok, now_ms(), kStatusStaleMs);

    auto* f_head  = assets().load_standard_font(metric::kTextTitle, app::StandardFontWeight::Bold);
    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    const auto text_at = [&](const char* s, const lv_font_t* font, lv_color_t colour, int y) {
        auto* l = lv_label_create(content_);
        lv_label_set_text(l, s);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, colour, 0);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
        return l;
    };

    const auto rule_at = [&](int y) {
        auto* r = lv_obj_create(content_);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
        lv_obj_set_style_bg_color(r, p.border, 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_align(r, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
    };

    // --- nothing has ever answered ----------------------------------------
    if (fresh.state == service::Liveness::NeverReached) {
        text_at(service::headline(fresh.state), face(f_head), p.error, 6);
        text_at("Nothing here is measured.", face(f_note), p.text_secondary, 25);
        rule_at(46);
        text_at("Waiting for a P4wnP1 service at", face(f_note), p.text_disabled, 56);
        text_at(endpoint_label().c_str(), face(f_value), p.brass, 72);
        render_hint();
        return;
    }

    // --- there is a reading, fresh or not ---------------------------------
    const bool live = fresh.state == service::Liveness::Live;
    const lv_color_t head_colour = live ? p.success
                                        : (fresh.state == service::Liveness::Lost ? p.error
                                                                                  : p.warning);
    text_at(service::headline(fresh.state), face(f_note), head_colour, 0);

    // The age is the whole point: a figure with no timestamp invites the
    // reader to assume it is current.
    char stamp[32];
    if (live) {
        std::snprintf(stamp, sizeof(stamp), "%s", endpoint_label().c_str());
    }
    else {
        char age[24];
        age_text(age, sizeof(age), fresh.age_ms);
        std::snprintf(stamp, sizeof(stamp), "last read %s", age);
    }
    {
        auto* where = lv_label_create(content_);
        lv_label_set_text(where, stamp);
        lv_obj_set_style_text_font(where, face(f_note), 0);
        lv_obj_set_style_text_color(where, live ? p.text_disabled : head_colour, 0);
        lv_obj_align(where, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 0);
    }
    rule_at(18);  // clear of the headline's descenders ("Service up")

    // When the reading is not current, every figure under it is last-known.
    // Dimming them is the difference between reporting and asserting.
    const lv_color_t value_colour = live ? p.text : p.text_disabled;
    const lv_color_t dim_colour = p.text_disabled;

    int y = 22;
    const auto row = [&](const char* name, const char* value, lv_color_t colour) {
        auto* k = lv_label_create(content_);
        lv_label_set_text(k, name);
        lv_obj_set_style_text_font(k, face(f_label), 0);
        lv_obj_set_style_text_color(k, p.text_secondary, 0);
        lv_obj_align(k, LV_ALIGN_TOP_LEFT, metric::kGutter, y);

        // Order matters: width and long-mode must be set BEFORE the text, or
        // LVGL computes the ellipsis against the content width (not the column
        // width) and the value wraps onto the next row instead of being dotted.
        // That wrap was the "RNDIS net, CDC ECM" bleeding onto the Target line.
        // The explicit one-line height is the belt-and-suspenders: a value can
        // never grow a second line, whatever the text.
        auto* v = lv_label_create(content_);
        lv_obj_set_style_text_font(v, face(f_value), 0);
        lv_obj_set_style_text_color(v, colour, 0);
        lv_obj_set_width(v, kScreenWidth - metric::kGutter * 2 - kValueColumn);
        lv_obj_set_height(v, lv_font_get_line_height(face(f_value)));
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        lv_label_set_text(v, value);
        lv_obj_align(v, LV_ALIGN_TOP_LEFT, metric::kGutter + kValueColumn, y);
        y += kListPitch;
        return v;
    };
    const auto shown = [&](bool emphasised) { return emphasised ? value_colour : dim_colour; };

    char buf[96];
    // Redaction is display-time only: the snapshot still holds the real
    // values and everything else still acts on them. On real hardware these
    // fields are the operator's own network, and the store requires
    // screenshots.
    const std::string usb = service::usb_summary(g_snapshot);
    const std::string usbeth = service::display_ip(service::interface_ip(g_snapshot, "usbeth"));
#ifdef __linux__
    // What wlan0 really has, not the engine's setting for it: that is its
    // access-point address (172.24.0.1), which is never on wlan0 here, and
    // showing it sent the owner looking for the console at an address that
    // answers nothing while the hotspot is off.
    const std::string wlan = service::display_ip(service::live_ipv4("wlan0"));
#else
    // The desktop simulator has no wlan0; it shows the mock engine's value.
    const std::string wlan = service::display_ip(service::interface_ip(g_snapshot, "wlan0"));
#endif
    const std::string wifi = service::describe_wifi(service::display_wifi(g_snapshot.wifi));

    // Five rows is what fits above the hint line: 22 + 5 x 14 = 92, and the
    // hint sits at 96..109. A sixth row is what printed "Jobs" through the
    // hint in 0.6.2 and 0.6.3.
    row("USB", g_snapshot.usb_ok ? usb.c_str() : "unknown", shown(g_snapshot.usb_composed));

    // Whether a computer is on the other end. Read here, not from the
    // service: the service does not say, and it is the first thing to check
    // when a payload "runs" and nothing types. Kept current between polls by
    // refresh_link().
    const service::UsbLink link = service::read_usb_link();
    target_value_ = row("Target", service::usb_link_action(link),
                        link == service::UsbLink::Connected ? p.success : p.warning);
    shown_link_ = static_cast<int>(link);

    row("Wi-Fi", g_snapshot.wifi_ok ? wifi.c_str() : "unavailable", shown(g_snapshot.wifi_ok));

    if (usbeth.empty() && wlan.empty()) {
        std::snprintf(buf, sizeof(buf), "none");
    }
    else {
        std::snprintf(buf, sizeof(buf), "%s%s%s%s%s",
                      usbeth.empty() ? "" : "usb ", usbeth.c_str(),
                      (!usbeth.empty() && !wlan.empty()) ? "   " : "",
                      wlan.empty() ? "" : "wlan ", wlan.c_str());
    }
    row("Address", buf, shown(!usbeth.empty() || !wlan.empty()));

    if (g_snapshot.reflexes_ok) {
        std::snprintf(buf, sizeof(buf), "%d running   %d/%d reflexes armed",
                      g_snapshot.jobs_running, g_snapshot.reflexes_armed, g_snapshot.reflexes);
    }
    else {
        std::snprintf(buf, sizeof(buf), "%d running", g_snapshot.jobs_running);
    }
    row("Jobs", buf, shown(g_snapshot.jobs_running > 0));

    render_hint();
}

void StatusScreen::render_hint() {
    using namespace view;
    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    if (hint_ && lv_obj_is_valid(hint_)) {
        lv_obj_delete(hint_);
    }
    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    auto* f_note = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);

    // The five icons under this line have no words of their own, so the line
    // names the one that is lit, then the three keys of the whole app.
    // Plain ASCII: the Font-Awesome LV_SYMBOL_* arrows do not exist in this
    // face, which is what drew garbage in 0.6.2.
    static constexpr const char* kIconNames[] = {
        "Exit the app", "Bold text", "Light / dark", "About", "Open the tools",
    };
    const int32_t lit = view_model().nav_cursor();
    const char* name = (lit >= 0 && lit < 5) ? kIconNames[lit] : "";
    char text[96];
    // Short enough for one line at 300 px. "arrows move" went: the arrows
    // are the only keys that light an icon, so the lit icon says it.
    std::snprintf(text, sizeof(text), "%s   |   Enter select   Tab pages", name);

    hint_ = lv_label_create(content_);
    const lv_font_t* hint_font = f_note ? f_note : &lv_font_montserrat_12;
    lv_obj_set_style_text_font(hint_, hint_font, 0);
    lv_obj_set_style_text_color(hint_, p.brass, 0);
    // Width, long mode and ONE line of height before the text, or LONG_DOT
    // does not clip: the label wrapped, and being bottom-anchored its second
    // line grew UP through the endpoint on the "No service" screen.
    lv_obj_set_width(hint_, kScreenWidth - metric::kGutter * 2);
    lv_obj_set_height(hint_, lv_font_get_line_height(hint_font));
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_DOT);
    lv_label_set_text(hint_, text);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_LEFT, metric::kGutter, -1);
}

void StatusScreen::nav_cursor_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<StatusScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render_hint();
    }
}

void StatusScreen::theme_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<StatusScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

} // namespace screen
