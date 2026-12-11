/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "onboarding.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "qr.h"
#include "reach.h"
#include "rpc_client.h"
#include "board.h"
#include "theme.h"
#include "token_source.h"
#include "ui_const.h"
#include "usbsw_frames.h"

#include <algorithm>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <string>

namespace view::widgets {
namespace {

// Welcome, the USB switch, the pages, sign in, the hotspot, all set.
constexpr int kStepCount = 6;
constexpr int kStepSwitch = 1;
constexpr int kStepPages = 2;
constexpr int kStepSignIn = 3;
constexpr int kStepHotspot = 4;

std::function<void()>& hotspot_card_handler() {
    static std::function<void()> handler;
    return handler;
}

// One line per page, the layout map shown on the "pages" step.
struct PageLine {
    const char* name;
    const char* purpose;
};
// The same names and order as the page titles (base_viewmodel.cpp), so the
// map matches what the Tab key walks.
constexpr PageLine kPages[] = {
    {"Status",    "the dashboard"},
    {"Cable", "build the USB gadget"},
    {"Payloads",  "run a script"},
    {"Loadouts",  "saved bundles"},
    {"Jobs",      "what is running now"},
    {"Network",   "Wi-Fi; Q shows the QR"},
    {"Bluetooth", "the radio, saved setups"},
    {"System",    "settings, hotspot, start"},
};
static_assert(sizeof(kPages) / sizeof(kPages[0]) == model::kAppPageCount,
              "the walkthrough's page map must list every page");

std::string api_base() {
    if (const char* v = dev_getenv("P4WNP1_API")) {
        return v;
    }
    return "http://127.0.0.1:8000";
}

// One "key over value" row, the walkthrough's only layout unit: a small grey
// label, then the value in bold under it, cut with "..." at `width`.
void add_row(lv_obj_t* parent, int x, int& y, int width, const char* key_text,
             const std::string& value, const lv_font_t* f_key, const lv_font_t* f_value,
             lv_color_t key_colour, lv_color_t value_colour) {
    auto* key = lv_label_create(parent);
    lv_obj_set_style_text_font(key, f_key, 0);
    lv_obj_set_style_text_color(key, key_colour, 0);
    lv_label_set_text(key, key_text);
    lv_obj_align(key, LV_ALIGN_TOP_LEFT, x, y);
    y += 12;

    auto* val = lv_label_create(parent);
    lv_obj_set_width(val, width);
    lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(val, f_value, 0);
    lv_obj_set_style_text_color(val, value_colour, 0);
    lv_label_set_text(val, value.c_str());
    lv_obj_align(val, LV_ALIGN_TOP_LEFT, x, y);
    y += 15;
}

// A single grey line along the bottom of the body.
void add_note(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_color_t colour,
              int x = 0, int width = 276) {
    auto* note = lv_label_create(parent);
    lv_obj_set_width(note, width);
    lv_obj_set_height(note, lv_font_get_line_height(font));  // one line, never two
    lv_label_set_long_mode(note, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(note, font, 0);
    lv_obj_set_style_text_color(note, colour, 0);
    lv_label_set_text(note, text);
    // On the body's bottom edge whatever the font's line height.
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, x, 96 - lv_font_get_line_height(font));
}

// Is an admin password still on its way? The engine's first boot writes
// firstboot.done when it finishes and the handoff copies the creds a moment
// later; no marker at all means the engine is not installed.
enum class CredsWait { Arriving, AlreadyHandled, NoEngine };

// Overwrite before letting go, so the freed heap does not keep the password.
void scrub(std::string& s) {
    std::fill(s.begin(), s.end(), '\0');
    s.clear();
}
void scrub(service::FirstRunCreds& c) {
    scrub(c.web_user);
    scrub(c.web_pass);
    scrub(c.wifi_ssid);
    scrub(c.wifi_psk);
    scrub(c.ssh_user);
    scrub(c.ssh_pass);
    c.present = false;
}

CredsWait creds_wait() {
    const char* root = dev_getenv("P4WNP1_STATE_DIR");
    const std::string dir = root && root[0] ? root : "/var/lib/p4wnp1";
    struct stat st {};
    if (stat(dir.c_str(), &st) != 0) {
        return CredsWait::NoEngine;
    }
    if (stat((dir + "/firstboot.done").c_str(), &st) != 0) {
        return CredsWait::Arriving; // first boot still running
    }
    // Done; the handoff follows within seconds. Past two minutes nothing is
    // coming: the password was handed over and acknowledged earlier.
    return (std::time(nullptr) - st.st_mtime) < 120 ? CredsWait::Arriving
                                                     : CredsWait::AlreadyHandled;
}

// The USB-SW switch, moving: the device's real side edge (frames built from
// photos of it, usbsw_frames.c) with the white slider going from HUB to USB
// (CM0) and the green light going out when it gets there -- the whole lesson
// of the page, shown, so it reads without the text.
//
// One animation drives it: a value 0..kSwitchLoop ms, repeating, mapped to
// hold-right / slide / hold-left, and the image's source set to the frame for
// that moment (only when it changes). The image is the animation's object, so
// lv_obj_clean() on the body deletes the animation with it.
constexpr int32_t kSwitchLoop = 3400;    // one full loop, ms
constexpr int32_t kHoldRight = 1000;     // green and red: still on HUB
constexpr int32_t kSlide = 420;          // the slider moving left

void switch_anim_cb(void* var, int32_t t) {
    auto* img = static_cast<lv_obj_t*>(var);
    int frame = USBSW_FRAME_COUNT - 1;   // arrived: green out
    if (t < kHoldRight) {
        frame = 0;
    } else if (t < kHoldRight + kSlide) {
        frame = 1 + ((t - kHoldRight) * (USBSW_SLIDE_FRAMES - 1)) / kSlide;
        if (frame > USBSW_SLIDE_FRAMES - 1) frame = USBSW_SLIDE_FRAMES - 1;
    }
    const void* src = &usbsw_frames[frame];
    if (lv_image_get_src(img) != src) {
        lv_image_set_src(img, src);
    }
}

void show_usb_switch(lv_obj_t* parent, int x, int y) {
    // The frames carry their own alpha (the device is cut out of the photo),
    // so the card's colour shows around it in light and dark mode alike.
    auto* frame = lv_obj_create(parent);
    lv_obj_remove_style_all(frame);
    lv_obj_set_size(frame, USBSW_FRAME_W, USBSW_FRAME_H);
    lv_obj_align(frame, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);

    auto* img = lv_image_create(frame);
    lv_image_set_src(img, &usbsw_frames[0]);
    lv_obj_center(img);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, img);
    lv_anim_set_exec_cb(&a, switch_anim_cb);
    lv_anim_set_values(&a, 0, kSwitchLoop);
    lv_anim_set_duration(&a, kSwitchLoop);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

} // namespace

Onboarding::Onboarding(lv_obj_t* parent,
                       viewmodel::BaseViewModel& view_model,
                       app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

void Onboarding::set_on_finish(FinishFn on_finish) {
    on_finish_ = std::move(on_finish);
}

void Onboarding::build() {
    if (core_obj_ || !parent_) {
        return;
    }

    // Opaque-ish backdrop. Unlike the help popup it is NOT click-to-dismiss:
    // first-run setup is a sequence to move through, not a thing to tap away.
    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(core_obj_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(core_obj_, LV_OPA_70, 0);
    lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);

    panel_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(panel_);
    lv_obj_set_size(panel_, 300, 154);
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
    auto* title_font = assets_.load_display_font(metric::kTextHeading);
    lv_obj_set_style_text_font(title_, title_font ? title_font : &lv_font_montserrat_14, 0);
    lv_obj_align(title_, LV_ALIGN_TOP_LEFT, 12, 9);

    badge_ = lv_label_create(panel_);
    auto* badge_font = assets_.load_standard_font(11);
    lv_obj_set_style_text_font(badge_, badge_font ? badge_font : &lv_font_montserrat_12, 0);
    lv_obj_set_style_radius(badge_, 3, 0);
    lv_obj_set_style_pad_hor(badge_, 6, 0);
    lv_obj_set_style_pad_ver(badge_, 2, 0);
    lv_obj_align(badge_, LV_ALIGN_TOP_RIGHT, -10, 7);

    body_ = lv_obj_create(panel_);
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, 276, 96);
    lv_obj_align(body_, LV_ALIGN_TOP_LEFT, 12, 32);
    lv_obj_set_style_pad_all(body_, 0, 0);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    // The footer is the keys of this step, drawn as keycaps (docs/UI.md);
    // set_footer() fills it.
    footer_ = lv_obj_create(panel_);
    lv_obj_remove_style_all(footer_);
    lv_obj_clear_flag(footer_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(footer_, 276, 16);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_LEFT, 12, -6);

    // Progress through the steps: a rank, one square a step (docs/UI.md).
    rank_box_ = lv_obj_create(panel_);
    lv_obj_remove_style_all(rank_box_);
    lv_obj_clear_flag(rank_box_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(rank_box_, 80, 12);
    lv_obj_align(rank_box_, LV_ALIGN_TOP_RIGHT, -12, 11);
    lv_obj_add_flag(rank_box_, LV_OBJ_FLAG_HIDDEN);

    lv_subject_add_observer_obj(view_model_.dark_mode_subject(), theme_observer_cb, core_obj_, this);
    apply_theme();
    hide();
}

void Onboarding::show() {
    if (!core_obj_) {
        build();
    }
    if (!core_obj_) {
        return;
    }
    step_ = 0;
    password_shown_ = false;
    hotspot_card_ = false;
    // Acknowledged already (seen, and waiting for the root helper to shred
    // the copy): not shown a second time.
    scrub(creds_);
    creds_ = service::firstrun_acknowledged() ? service::FirstRunCreds{}
                                              : service::read_firstrun_creds();
    render_step();
    lv_obj_move_foreground(core_obj_);
    lv_obj_remove_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
    if (!creds_timer_) {
        creds_timer_ = lv_timer_create(creds_timer_cb, 1000, this);
    }
}

void Onboarding::show_hotspot_card() {
    if (!core_obj_) {
        build();
    }
    if (!core_obj_ || (visible() && !hotspot_card_)) {
        return;  // the walkthrough has its own hotspot step; leave it be
    }
    hotspot_card_ = true;
    // Nothing of the first-run handoff: this card is safe to show any number
    // of times, and the remote mirror may show it (holds_secret() is false).
    scrub(creds_);
    password_shown_ = false;
    stop_creds_timer();
    render_step();
    lv_obj_move_foreground(core_obj_);
    lv_obj_remove_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void Onboarding::hide() {
    stop_creds_timer();
    // The labels and the QR code hold the password too: drop them with the
    // copy. show() renders again from a fresh read.
    scrub(creds_);
    if (body_ && lv_obj_is_valid(body_)) {
        lv_obj_clean(body_);
    }
    if (core_obj_ && lv_obj_is_valid(core_obj_)) {
        lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
    }
}

void Onboarding::stop_creds_timer() {
    if (creds_timer_) {
        lv_timer_delete(creds_timer_);
        creds_timer_ = nullptr;
    }
}

void Onboarding::creds_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<Onboarding*>(lv_timer_get_user_data(timer));
    if (!self || !self->visible()) {
        return;
    }
    if (!self->creds_.web_pass.empty()) {
        self->stop_creds_timer(); // arrived; nothing more to wait for
        return;
    }
    service::FirstRunCreds fresh = service::firstrun_acknowledged()
                                       ? service::FirstRunCreds{}
                                       : service::read_firstrun_creds();
    if (fresh.web_pass.empty()) {
        return;
    }
    self->creds_ = std::move(fresh);
    // Only the steps that show (or talk about) the password change.
    if (self->step_ >= kStepSignIn) {
        self->render_step();
    }
    self->stop_creds_timer();
}

bool Onboarding::visible() const {
    return core_obj_ && lv_obj_is_valid(core_obj_) &&
           !lv_obj_has_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

bool Onboarding::holds_secret() const {
    // The whole walkthrough, not just the Connect step: a viewer could step
    // to it with the mirror's own keys.
    return visible() && !creds_.web_pass.empty();
}

bool Onboarding::handle_key(uint32_t key) {
    if (!visible()) {
        return false;
    }
    if (hotspot_card_) {
        if (key == LV_KEY_ENTER || key == LV_KEY_ESC) {
            hotspot_card_ = false;
            hide();  // acknowledges nothing: there is no secret on this card
        }
        return true;
    }
    switch (key) {
        case LV_KEY_RIGHT:
        case LV_KEY_DOWN:
        case LV_KEY_ENTER:
            if (step_ < kStepCount - 1) {
                ++step_;
                render_step();
            }
            else {
                finish(true);
            }
            return true;
        case LV_KEY_LEFT:
        case LV_KEY_UP:
            if (step_ > 0) {
                --step_;
                render_step();
            }
            return true;
        case LV_KEY_ESC:
            finish(false);
            return true;
        default:
            // Swallow everything else while the walkthrough is up, so a stray
            // key cannot drive the screen behind it.
            return true;
    }
}

void Onboarding::finish(bool acknowledged) {
    hide();
    if (on_finish_) {
        // Never acknowledge a password the owner did not see: the ack shreds
        // every copy, and a finish before the handoff landed would otherwise
        // have destroyed the only one on the next handoff run.
        on_finish_(acknowledged && password_shown_);
    }
}

void Onboarding::render_step() {
    if (!body_ || !lv_obj_is_valid(body_)) {
        return;
    }
    lv_obj_clean(body_);

    const auto p = view::palette(view_model_.is_dark_mode());
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };
    auto* f_body = assets_.load_standard_font(12, app::StandardFontWeight::Regular);
    auto* f_small = assets_.load_standard_font(11, app::StandardFontWeight::Regular);
    auto* f_value = assets_.load_standard_font(12, app::StandardFontWeight::Bold);
    auto* f_small_bold = assets_.load_standard_font(11, app::StandardFontWeight::Bold);

    set_progress(step_ + 1 - 1, kStepCount);

    const auto wrapped = [&](const char* text, const lv_font_t* font, lv_color_t colour, int y) {
        auto* l = lv_label_create(body_);
        lv_obj_set_width(l, 276);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, colour, 0);
        lv_label_set_text(l, text);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, y);
        return l;
    };

    // Place a following paragraph just under `above`, using its ACTUAL rendered
    // height rather than a hardcoded offset -- the standard font loaded on the
    // device has a taller line box than the desktop fallback, so a fixed y that
    // looked right in the sim overlapped the last wrapped line on real hardware.
    const auto stacked_y = [](lv_obj_t* above) -> int {
        lv_obj_update_layout(above);
        return lv_obj_get_y(above) + lv_obj_get_height(above) + 8;
    };

    if (hotspot_card_) {
        // The badge says which kind of on: sharing internet, or local only.
        lv_label_set_text(title_, "Hotspot is on");
        show_word_badge();
        lv_label_set_text(badge_, service::read_sharing_hotspot().sharing ? "ON" : "LOCAL");
        render_hotspot(face(f_small), face(f_value));
        set_footer("Enter close");
        apply_theme();
        return;
    }

    switch (step_) {
        case 0: {
            lv_label_set_text(title_, "Welcome");
            auto* lead = wrapped(
                "P4wnP1 turns this device into a USB and network tool.",
                face(f_body), p.text, 0);
            auto* next = wrapped("One switch to set first, on the next page.",
                                 face(f_small_bold), p.brass, stacked_y(lead));
            wrapped("Tab: next page. Arrows: move. H: help.",
                    face(f_small), p.text_secondary, stacked_y(next));
            set_footer("Enter next  Esc skip the tour");
            break;
        }
        case kStepSwitch: {
            // The one hardware step. Until the white USB-SW switch on the
            // side is slid LEFT, the CM0's USB goes to the hub, not to the
            // USB-C port beside it, and no computer ever sees a gadget --
            // with nothing on screen to say why. The lights beside it say
            // which side it is on: green and red together, still the hub;
            // red alone, USB is ready.
            // The instruction is the title; the picture shows it (the whole
            // side of the device, and a magnifier on the switch, which is a
            // 2 mm nub); one line under it says how to tell it worked.
            lv_label_set_text(title_, "Slide USB-SW to the left");
            show_usb_switch(body_, 0, 0);
            // The lights, drawn as lights: two dots then "not yet", one red
            // dot then "USB is ready" in the success colour. (The words used
            // to be red, which read as an error on the one page that is
            // about getting it right.)
            int x = 0;
            const int y = USBSW_FRAME_H;
            auto led = [&](lv_color_t colour) {
                auto* dot = lv_obj_create(body_);
                lv_obj_remove_style_all(dot);
                lv_obj_set_size(dot, 7, 7);
                lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
                lv_obj_set_style_bg_color(dot, colour, 0);
                lv_obj_align(dot, LV_ALIGN_TOP_LEFT, x, y + 4);
                x += 10;
            };
            auto caption = [&](const char* text, const lv_font_t* font, lv_color_t colour) {
                auto* label = lv_label_create(body_);
                lv_obj_set_style_text_font(label, font, 0);
                lv_obj_set_style_text_color(label, colour, 0);
                lv_label_set_text(label, text);
                lv_obj_align(label, LV_ALIGN_TOP_LEFT, x + 2, y);
                lv_obj_update_layout(label);
                x += 2 + lv_obj_get_width(label) + 16;
            };
            const lv_color_t kLedGreen = lv_color_hex(0x2FB55A);
            const lv_color_t kLedRed = lv_color_hex(0xE0352B);
            led(kLedGreen);
            led(kLedRed);
            caption("not yet", face(f_small), p.text_secondary);
            led(kLedRed);
            caption("USB is ready", face(f_small_bold), p.success);
            set_footer("\xE2\x86\x90 back  Enter next  Esc skip");
            break;
        }
        case kStepPages: {
            lv_label_set_text(title_, "The pages");
            // Two columns of four, in Tab order down then across: the number,
            // the name in brass, what it is for under it. Eight one-line rows
            // would not fit the 96 px body.
            constexpr int kColumnWidth = 136;
            constexpr int kRowPitch = 24;
            int index = 0;
            for (const auto& page : kPages) {
                const int x = (index / 4) * (kColumnWidth + 4);
                const int y = (index % 4) * kRowPitch;

                auto* number = lv_label_create(body_);
                lv_obj_set_style_text_font(number, face(f_small), 0);
                lv_obj_set_style_text_color(number, p.text_disabled, 0);
                lv_label_set_text_fmt(number, "%d", index + 1);
                lv_obj_align(number, LV_ALIGN_TOP_LEFT, x, y + 1);

                auto* name = lv_label_create(body_);
                lv_obj_set_style_text_font(name, face(f_small_bold), 0);
                lv_obj_set_style_text_color(name, p.brass, 0);
                lv_label_set_text(name, page.name);
                lv_obj_align(name, LV_ALIGN_TOP_LEFT, x + 12, y - 1);

                auto* purpose = lv_label_create(body_);
                lv_obj_set_width(purpose, kColumnWidth - 12);
                // One line, never two: a fixed height makes LONG_DOT cut.
                lv_obj_set_height(purpose, lv_font_get_line_height(face(f_small)));
                lv_label_set_long_mode(purpose, LV_LABEL_LONG_DOT);
                lv_obj_set_style_text_font(purpose, face(f_small), 0);
                lv_obj_set_style_text_color(purpose, p.text_secondary, 0);
                lv_label_set_text(purpose, page.purpose);
                lv_obj_align(purpose, LV_ALIGN_TOP_LEFT, x + 12, y + 11);
                ++index;
            }
            set_footer("\xE2\x86\x90 back  Enter next  Esc skip");
            break;
        }
        case kStepSignIn: {
            lv_label_set_text(title_, "Sign in to the web console");
            render_signin(face(f_small), face(f_value));
            set_footer("\xE2\x86\x90 back  Enter next  Esc skip");
            break;
        }
        case kStepHotspot: {
            const service::SharingHotspot hs = service::read_sharing_hotspot();
            lv_label_set_text(title_, hs.active ? "Or use the hotspot (on)" : "Or use the hotspot");
            render_hotspot(face(f_small), face(f_value));
            set_footer("\xE2\x86\x90 back  Enter next  Esc skip");
            break;
        }
        default: {
            lv_label_set_text(title_, "All set");
            // Said on the last page, whichever branch: an app that opens by
            // itself at every boot is a surprise unless you were told, and
            // the way to stop it is one switch away.
            static constexpr const char* kAutoStart =
                "P4wnP1 starts at every boot. Off: System > Auto-start.";
            lv_obj_t* lead = nullptr;
            if (password_shown_) {
                // Two blocks only, so the bold boot line below always fits.
                // (The hotspot card coming back is shown, not told: it
                // appears each time the hotspot is turned on.)
                lead = wrapped("Written the password down? It is shown only "
                               "once; Enter clears it.",
                               face(f_body), p.text, 0);
            }
            else if (!creds_.web_pass.empty()) {
                // It arrived after the Sign-in page was passed, so it has not
                // been on screen. Asking whether it was written down (as this
                // did, keyed on the creds rather than on password_shown_)
                // claimed it had been; and Enter here acknowledges nothing.
                lead = wrapped("The admin password just arrived. Go back "
                               "with Left to the Sign-in page to see it.",
                               face(f_body), p.text, 0);
            }
            else if (creds_wait() == CredsWait::Arriving) {
                lead = wrapped("The admin password has not arrived yet. It is "
                               "shown the next time P4wnP1 opens.",
                               face(f_body), p.text, 0);
            }
            else {
                lead = wrapped("You are ready to go. Press Enter to finish; open Help "
                               "with H on any page if you need it again.",
                               face(f_body), p.text, 0);
            }
            // Bold and in the accent colour: the one line on this page about
            // what the device will do on its own from now on.
            wrapped(kAutoStart, face(f_small_bold), p.brass, stacked_y(lead));
            set_footer("\xE2\x86\x90 back  Enter finish");
            break;
        }
    }

    apply_theme();
}

// Your own network first: most owners set the device up on their Wi-Fi, and
// the console is already reachable there with nothing more to do.
void Onboarding::render_signin(const lv_font_t* f_small, const lv_font_t* f_value) {
    const auto p = view::palette(view_model_.is_dark_mode());
    const std::string admin_user = creds_.web_user.empty() ? "admin" : creds_.web_user;
    bool on_wifi = false;
    const std::string lan = service::lan_console_address(&on_wifi);
    const char* where = on_wifi ? "On your Wi-Fi, open" : "Web console (no Wi-Fi yet)";
    const std::string lan_text = lan.empty() ? std::string("not on a network yet") : lan;
    const lv_color_t lan_colour = lan.empty() ? p.text_disabled : p.text;

    if (!creds_.web_pass.empty()) {
        // The password gets the full width, so it is never cut with "...": a
        // password missing its end is worse than none. Too wide for the bold
        // face even so, it drops to the small one.
        const lv_font_t* pw_font = f_value;
        lv_point_t size{};
        lv_text_get_size(&size, creds_.web_pass.c_str(), f_value, 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_NONE);
        if (size.x > 276) {
            pw_font = f_small;
        }
        int y = 0;
        add_row(body_, 0, y, 276, "Admin password (shown only this once)", creds_.web_pass,
                f_small, pw_font, p.text_secondary, p.brass);
        password_shown_ = true;

        // Under it, a QR of the password: a phone camera reads it as text, so
        // it can be copied instead of retyped from a 1.9" screen (one was,
        // and l, I and 1 came back wrong). The bare password, never a URL: a
        // password does not belong in a link. The remote mirror withholds the
        // whole walkthrough, so the code never leaves the device.
        constexpr int kQr = 58;  // + 8 quiet zone = 66: y 30..96, the body's foot
        lv_obj_t* qr = view::make_qr(body_, creds_.web_pass, kQr);
        lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 0, y + 3);

        constexpr int x = 78;
        constexpr int w = 276 - x;
        y += 3;
        add_row(body_, x, y, w, "Admin user", admin_user, f_small, f_value, p.text_secondary,
                p.text);
        add_row(body_, x, y, w, where, lan_text, f_small, f_value, p.text_secondary, lan_colour);
        add_note(body_, "Scan to copy the password.", f_small, p.text_disabled, x, w);
        return;
    }

    int y = 0;
    add_row(body_, 0, y, 276, "Admin user", admin_user, f_small, f_value, p.text_secondary, p.text);
    // Short, so it fits the row: a file path here ran past the card's edge.
    // The value replaces it when the handoff lands.
    const char* why = "needs the P4wnP1 engine";
    switch (creds_wait()) {
        case CredsWait::Arriving:       why = "arriving..."; break;
        case CredsWait::AlreadyHandled: why = "shown at first setup"; break;
        case CredsWait::NoEngine:       break;
    }
    add_row(body_, 0, y, 276, "Admin password", why, f_small, f_value, p.text_secondary,
            p.text_disabled);
    add_row(body_, 0, y, 276, where, lan_text, f_small, f_value, p.text_secondary, lan_colour);
    add_note(body_, on_wifi ? "Phone not on that Wi-Fi? Next page: the hotspot."
                            : "For a phone, next page: the hotspot.",
             f_small, p.text_disabled);
}

// The hotspot route: the device's own network, for a phone that is not on the
// owner's Wi-Fi. Name, key and QR are the engine's AP identity, which the
// sharing hotspot broadcasts.
void Onboarding::render_hotspot(const lv_font_t* f_small, const lv_font_t* f_value) {
    const auto p = view::palette(view_model_.is_dark_mode());

    // The engine's live AP config is the source of truth for what the device
    // actually broadcasts, so the QR always matches the real hotspot. The
    // one-time handoff is only a fallback for when the RPC is unavailable
    // (e.g. the token has not synced yet).
    std::string ssid;
    std::string psk;
    {
        service::RpcClient client(api_base(), service::default_token_path());
        client.set_timeout_ms(1200);
        const service::RpcClient::WifiInfo wifi = client.fetch_wifi_info();
        if (wifi.ok && !wifi.ap_psk.empty()) {
            ssid = wifi.ap_ssid;
            psk = wifi.ap_psk;
        }
    }
    if (psk.empty()) {
        ssid = creds_.wifi_ssid;
        psk = creds_.wifi_psk;
    }
    const bool have = !ssid.empty() && !psk.empty();

    // make_qr draws `size` plus a 4 px quiet zone each side: 80 wide, so the
    // text column starts 16 px clear of its white margin.
    constexpr int kQr = 72;
    constexpr int text_x = 96;
    if (have) {
        lv_obj_t* qr = view::make_qr(body_, view::wifi_qr_payload(ssid, psk), kQr);
        lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 0, 0);
    }
    else {
        auto* none = lv_label_create(body_);
        lv_obj_set_style_text_font(none, f_small, 0);
        lv_obj_set_style_text_color(none, p.text_disabled, 0);
        lv_label_set_text(none, "Hotspot\nnot set");
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, 0, 0);
    }

    int y = 0;
    const int w = 276 - text_x;
    // The name is drawn without the emoji the device has no glyph for; the QR
    // carries it exactly.
    add_row(body_, text_x, y, w, "Hotspot name", have ? view::displayable(ssid, f_value) : "-",
            f_small, f_value, p.text_secondary, p.text);
    add_row(body_, text_x, y, w, "Wi-Fi password", have ? psk : "-", f_small, f_value,
            p.text_secondary, p.brass);
    // Local only shows 192.168.44.1, the address a phone keeps on Wi-Fi when
    // that Wi-Fi has no internet (see service::hotspot_console).
    const service::SharingHotspot hs = service::read_sharing_hotspot();
    add_row(body_, text_x, y, w, "Then open", service::hotspot_console(hs), f_small, f_value,
            p.text_secondary, p.text);

    if (hs.active && hs.sharing) {
        const std::string alt = std::string("Scan to join. ") + service::kHotspotGateway + " works too.";
        add_note(body_, alt.c_str(), f_small, p.text_disabled);
    }
    else if (hs.active) {
        add_note(body_, "No internet: local only. Scan to join.", f_small, p.warning);
    }
    else if (hs.known && !hs.sharing) {
        add_note(body_, "Off: System > Hotspot. No internet: local only.", f_small, p.warning);
    }
    else if (hs.known) {
        add_note(body_, "It is off now. Turn it on: System > Hotspot.", f_small, p.warning);
    }
    else {
        add_note(body_, "The hotspot needs the P4wnP1 engine.", f_small, p.text_disabled);
    }
}

void Onboarding::apply_theme() {
    if (!panel_) {
        return;
    }
    const auto colors = view::palette(view_model_.is_dark_mode());
    lv_obj_set_style_bg_color(panel_, colors.surface, 0);
    lv_obj_set_style_border_color(panel_, colors.border, 0);
    lv_obj_set_style_shadow_color(panel_, lv_color_black(), 0);
    lv_obj_set_style_text_color(title_, colors.text, 0);
    lv_obj_set_style_bg_color(badge_, colors.brass, 0);
    lv_obj_set_style_bg_opa(badge_, LV_OPA_20, 0);
    lv_obj_set_style_text_color(badge_, colors.brass, 0);
    set_footer(footer_spec_);
    if (!lv_obj_has_flag(rank_box_, LV_OBJ_FLAG_HIDDEN)) set_progress(progress_, progress_count_);
}

void Onboarding::theme_observer_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<Onboarding*>(lv_observer_get_user_data(observer));
    if (self && self->visible()) {
        self->render_step();
    }
    else if (self) {
        self->apply_theme();
    }
}

void set_hotspot_card_handler(std::function<void()> handler) {
    hotspot_card_handler() = std::move(handler);
}

void request_hotspot_card() {
    if (auto& h = hotspot_card_handler()) {
        h();
    }
}

} // namespace view::widgets

namespace view::widgets {

void Onboarding::set_footer(const std::string& spec) {
    footer_spec_ = spec;
    if (!footer_ || !lv_obj_is_valid(footer_)) {
        return;
    }
    lv_obj_clean(footer_);
    const auto p = view::palette(view_model_.is_dark_mode());
    const view::board::Type t = view::board::type(assets_);
    // Keys when the spec starts with one; otherwise a sentence.
    bool keys = false;
    for (const char* k : {"Enter ", "Esc ", "Del ", "Tab ", "Space ", "\xE2\x86\x90 "}) {
        keys = keys || spec.rfind(k, 0) == 0;
    }
    if (!keys) {
        view::board::text(footer_, spec.c_str(), t.note, p.text_disabled, 0, 1);
        return;
    }
    view::board::key_hints(footer_, spec.c_str(), t, p, 0, 0);
}

void Onboarding::set_progress(int index, int count) {
    progress_ = index;
    progress_count_ = count;
    if (!rank_box_ || !lv_obj_is_valid(rank_box_)) {
        return;
    }
    lv_obj_add_flag(badge_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(rank_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(rank_box_);
    constexpr int kSide = 8;
    lv_obj_set_size(rank_box_, count * kSide + 2, kSide + 2);
    view::board::rank(rank_box_, 1, 1, count, kSide, view::palette(view_model_.is_dark_mode()), index);
}

void Onboarding::show_word_badge() {
    if (rank_box_ && lv_obj_is_valid(rank_box_)) {
        lv_obj_add_flag(rank_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (badge_ && lv_obj_is_valid(badge_)) {
        lv_obj_remove_flag(badge_, LV_OBJ_FLAG_HIDDEN);
    }
}

} // namespace view::widgets
