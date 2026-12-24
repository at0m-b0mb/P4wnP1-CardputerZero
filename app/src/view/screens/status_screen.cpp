/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "status_screen.h"

#include "asset_manager.h"
#include "board.h"
#include "bindings.h"
#include "reach.h"
#include "redact.h"
#include "input_activity.h"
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

std::string token_path() {
    return service::default_token_path();
}

// Where the panel is talking and how far to believe it: the engine's own
// socket, or an old engine's port with nothing checked.
// Short, because it sits on the headline's row.
std::string endpoint_stamp() {
    return service::endpoint_stamp(service::engine_endpoint());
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
int g_misses = 0;  // unanswered polls in a row (service::record_attempt)

// Set once the first poll has run, successful or not: a page that reports
// "not reached" still has something to draw, and re-polling a dead engine on
// every Tab would wait out the full timeout each time.
bool g_loaded = false;
constexpr int kStatusTimeoutMs = 1200;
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
    // Not while the operator is still pressing: this call blocks the
    // thread that reads the keyboard (service/input_activity.h). The
    // timer keeps its period and comes round again.
    if (service::keys_recently_active()) {
        return;
    }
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
    if (clock_ && lv_obj_is_valid(clock_)) {
        const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
        const service::Freshness fresh = service::assess(
            g_ever_reached, g_last_ok_ms, g_last_attempt_ok, now_ms(), kStatusStaleMs);
        view::board::set_clock(clock_, static_cast<int>(now_ms() - g_last_ok_ms), kStatusStaleMs,
                               fresh.state == service::Liveness::Lost, view::palette(dark));
    }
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
    service::RpcClient client(service::engine_endpoint(), token_path());
    client.set_timeout_ms(service::poll_timeout_ms(g_misses, kStatusTimeoutMs));
    const service::StatusSnapshot fresh = client.fetch_status();

    // "Answered" means at least one of the five reads came back. A device
    // whose Wi-Fi subsystem is unavailable still counts as reachable.
    const bool answered = fresh.usb_ok || fresh.net_ok || fresh.wifi_ok || fresh.jobs_ok;
    // One miss is not "Lost": it is confirmed by a quick second poll first
    // (service/freshness.h, "one slow answer is not a lost service").
    g_last_attempt_ok = service::record_attempt(answered, g_misses);
    if (answered) {
        g_snapshot = fresh;
        g_ever_reached = true;
        g_last_ok_ms = now_ms();
    }
    if (poll_timer_) {
        lv_timer_set_period(poll_timer_, service::next_poll_ms(g_misses, kStatusPollMs));
        if (service::confirming(g_misses)) {
            lv_timer_reset(poll_timer_);  // count the retry from now, not from this poll's start
        }
    }
    render();
}

void StatusScreen::build_content(lv_obj_t* content) {
    content_ = content;
    lv_subject_add_observer_obj(view_model().nav_cursor_subject(), nav_cursor_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), theme_changed, content, this);
    // Entering a page must not block on the engine. Tab rebuilds the screen,
    // and this poll used to run while the key was still being handled. Once
    // this page has data, draw it and let the timer refresh when keys settle.
    if (!service::skip_entry_fetch(g_loaded)) {
        poll();
        g_loaded = true;
    } else if (g_ever_reached) {
        // The page timer was deleted when we left; time passed on other
        // pages. Without this, assess() sees the gap as "stale" and the
        // headline flashes "Not refreshing" until the first timer poll.
        // The engine was live when we left; trust that until the timer
        // can check (one poll interval, at most).
        g_last_ok_ms = now_ms();
    }
    poll_timer_ = lv_timer_create(poll_timer_cb, service::next_poll_ms(g_misses, kStatusPollMs), this);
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
    clock_ = nullptr;

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const board::Type t = board::type(assets());
    const service::Freshness fresh = service::assess(
        g_ever_reached, g_last_ok_ms, g_last_attempt_ok, now_ms(), kStatusStaleMs);

    // --- nothing has ever answered ----------------------------------------
    if (fresh.state == service::Liveness::NeverReached) {
        board::text(content_, service::headline(fresh.state), t.heading, p.error,
                    metric::kGutter, 4);
        board::text(content_, "Nothing here is measured.", t.note, p.text_secondary,
                    metric::kGutter, 30);
        board::rule(content_, metric::kGutter, 50, kScreenWidth - metric::kGutter * 2, p.border);
        const service::EngineEndpoint where = service::engine_endpoint();
        if (where.link == service::EngineLink::Refused) {
            // This engine has a socket of its own and no trustworthy one is
            // there. Port 8000 is not asked instead (engine_endpoint.h), so
            // the page says what it is waiting for and why, in a sentence
            // rather than as an address.
            board::caption(content_, "Waiting for the engine's socket", t, p, metric::kGutter, 58);
            board::text(content_, service::endpoint_label(where).c_str(), t.note, p.text,
                        metric::kGutter, 72);
        }
        else {
            board::caption(content_, "Waiting for the service at", t, p, metric::kGutter, 58);
            board::text(content_, service::endpoint_label(where).c_str(), t.mono, p.text,
                        metric::kGutter, 72);
        }
        render_hint();
        return;
    }

    // --- there is a reading, fresh or not ---------------------------------
    // The headline in the serif, beside the clock: the clock's ring is the
    // reading's age against the point where it stops counting as current
    // (docs/UI.md, "the clock"). Its colour follows the headline's.
    const bool live = fresh.state == service::Liveness::Live;
    const bool lost = fresh.state == service::Liveness::Lost;
    const lv_color_t head_colour = live ? p.success : (lost ? p.error : p.warning);
    clock_ = board::clock(content_, metric::kGutter, 6, 14, p);
    board::set_clock(clock_, static_cast<int>(now_ms() - g_last_ok_ms), kStatusStaleMs, lost, p);
    board::text(content_, service::headline(fresh.state), t.heading, head_colour,
                metric::kGutter + 20, 1);

    // The age is the whole point: a figure with no timestamp invites the
    // reader to assume it is current.
    char stamp[32];
    if (live) {
        std::snprintf(stamp, sizeof(stamp), "%s", endpoint_stamp().c_str());
    }
    else {
        char age[24];
        age_text(age, sizeof(age), fresh.age_ms);
        std::snprintf(stamp, sizeof(stamp), "last read %s", age);
    }
    {
        auto* where = lv_label_create(content_);
        lv_label_set_text(where, stamp);
        lv_obj_set_style_text_font(where, live ? t.mono : t.note, 0);
        lv_obj_set_style_text_color(where, live ? p.text_disabled : head_colour, 0);
        lv_obj_align(where, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 6);
    }
    board::rule(content_, metric::kGutter, 25, kScreenWidth - metric::kGutter * 2, p.border);

    // When the reading is not current, every figure under it is last-known.
    // Dimming them is the difference between reporting and asserting.
    const lv_color_t value_colour = live ? p.text : p.text_disabled;
    const lv_color_t dim_colour = p.text_disabled;

    // Five rows: 28 + 5 x 13 = 93, and the hint line starts at 95. A sixth
    // row is what printed "Jobs" through the hint in 0.6.2 and 0.6.3.
    constexpr int kRowsTop = 28;
    constexpr int kRowPitch = 13;
    int y = kRowsTop;
    const int value_x = metric::kGutter + kValueColumn;
    const int value_w = kScreenWidth - metric::kGutter - value_x;
    const auto row = [&](const char* name, const char* value, lv_color_t colour,
                         const lv_font_t* font) {
        // The caption is 10 px against a 12 px value: drop it 2 px so the two
        // share a baseline.
        board::caption(content_, name, t, p, metric::kGutter, y + 2);
        auto* v = board::line(content_, value, font, colour, value_x,
                              y + (font == t.mono ? 1 : 0), value_w);
        y += kRowPitch;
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

    row("USB", g_snapshot.usb_ok ? usb.c_str() : "unknown", shown(g_snapshot.usb_composed),
        g_snapshot.usb_composed ? t.strong : t.text);

    // Whether a computer is on the other end. Read here, not from the
    // service: the service does not say, and it is the first thing to check
    // when a payload "runs" and nothing types. Kept current between polls by
    // refresh_link().
    const service::UsbLink link = service::read_usb_link();
    target_value_ = row("Target", service::usb_link_action(link),
                        link == service::UsbLink::Connected ? p.success : p.warning, t.strong);
    shown_link_ = static_cast<int>(link);

    row("Wi-Fi", g_snapshot.wifi_ok ? wifi.c_str() : "unavailable", shown(g_snapshot.wifi_ok),
        t.text);

    // Addresses are quoted exactly, so they are set in the mono.
    if (usbeth.empty() && wlan.empty()) {
        std::snprintf(buf, sizeof(buf), "none");
    }
    else {
        std::snprintf(buf, sizeof(buf), "%s%s%s%s%s",
                      usbeth.empty() ? "" : "usb ", usbeth.c_str(),
                      (!usbeth.empty() && !wlan.empty()) ? "  " : "",
                      wlan.empty() ? "" : "wlan ", wlan.c_str());
    }
    row("Address", buf, shown(!usbeth.empty() || !wlan.empty()), t.mono);

    if (g_snapshot.reflexes_ok) {
        std::snprintf(buf, sizeof(buf), "%d running   %d of %d reflexes armed",
                      g_snapshot.jobs_running, g_snapshot.reflexes_armed, g_snapshot.reflexes);
    }
    else {
        std::snprintf(buf, sizeof(buf), "%d running", g_snapshot.jobs_running);
    }
    row("Jobs", buf, shown(g_snapshot.jobs_running > 0), t.text);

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
    // The five icons under this line have no words of their own, so the line
    // names the one that is lit, then the three keys of the whole app.
    // Plain ASCII: the Font-Awesome LV_SYMBOL_* arrows do not exist in this
    // face, which is what drew garbage in 0.6.2.
    static constexpr const char* kIconNames[] = {
        "Exit the app", "Bold text", "Light / dark", "About", "Open the tools",
    };
    const int32_t lit = view_model().nav_cursor();
    const char* name = (lit >= 0 && lit < 5) ? kIconNames[lit] : "";
    // "arrows move" went: the arrows are the only keys that light an icon,
    // so the lit icon says it.
    // The lit icon's name in brass, then the two keys of the whole app as
    // caps. One row, held in a container so it can be replaced whole.
    const board::Type t = board::type(assets());
    hint_ = lv_obj_create(content_);
    lv_obj_remove_style_all(hint_);
    lv_obj_clear_flag(hint_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(hint_, kScreenWidth - metric::kGutter * 2, 15);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_LEFT, metric::kGutter, -1);
    board::line(hint_, name, t.strong, p.brass, 0, 0, 110);
    auto* keys = board::key_hints(hint_, "Enter select  Tab pages", t, p, 0, 0);
    lv_obj_align(keys, LV_ALIGN_TOP_RIGHT, 0, 0);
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
