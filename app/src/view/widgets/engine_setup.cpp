/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "engine_setup.h"
#include "text_bounds.h"

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "linux_input.h"
#include "board.h"
#include "ui_const.h"
#include "theme.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace view::widgets {
namespace {

namespace eng = service::engine;

constexpr int kBodyW = 276;
constexpr int kBodyH = 96;
constexpr int kMaxDots = 22;          // masked characters drawn in the field

const lv_font_t* or_default(lv_font_t* f) {
    return f ? f : &lv_font_montserrat_12;
}

// A short version for the badge-sized places: "0.9.1~rc7-8" stays whole (it is
// what the owner can look up), only an epoch would be dropped.
std::string shown_version(const std::string& v) {
    const auto colon = v.find(':');
    return colon == std::string::npos ? v : v.substr(colon + 1);
}

lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t colour,
                     const std::string& text, int x, int y, int width = 0) {
    auto* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, colour, 0);
    if (width > 0) {
        lv_obj_set_width(l, width);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    lv_label_set_text(l, text.c_str());
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

lv_obj_t* make_wrapped(lv_obj_t* parent, const lv_font_t* font, lv_color_t colour,
                       const std::string& text, int x, int y, int width) {
    auto* l = lv_label_create(parent);
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, colour, 0);
    lv_label_set_text(l, text.c_str());
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

int below(lv_obj_t* above, int gap) {
    lv_obj_update_layout(above);
    return lv_obj_get_y(above) + lv_obj_get_height(above) + gap;
}

// The package marks: a filled dot (on the device, or done), a ring (will
// download), a brass dot (the engine itself, or working on it now).
lv_obj_t* make_dot(lv_obj_t* parent, int x, int y, int size) {
    auto* d = lv_obj_create(parent);
    lv_obj_remove_style_all(d);
    lv_obj_set_size(d, size, size);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(d, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_clear_flag(d, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    return d;
}

void style_dot(lv_obj_t* d, bool filled, lv_color_t colour) {
    lv_obj_set_style_bg_color(d, colour, 0);
    lv_obj_set_style_bg_opa(d, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(d, colour, 0);
    lv_obj_set_style_border_width(d, filled ? 0 : 1, 0);
    lv_obj_set_style_border_opa(d, LV_OPA_COVER, 0);
}

void pulse_cb(void* obj, int32_t v) {
    lv_obj_set_style_opa(static_cast<lv_obj_t*>(obj), static_cast<lv_opa_t>(v), 0);
}

// Breathe an object's opacity: the caret, a package being worked on.
void pulse(lv_obj_t* obj, int32_t period_ms, lv_opa_t low) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, pulse_cb);
    lv_anim_set_values(&a, LV_OPA_COVER, low);
    lv_anim_set_duration(&a, period_ms / 2);
    lv_anim_set_playback_duration(&a, period_ms / 2);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

// The result mark: a circle with a tick (done) or an exclamation (failed),
// drawn with lines so it needs no symbol glyph in the device's font.
void make_result_mark(lv_obj_t* parent, bool ok, lv_color_t colour, lv_color_t ink) {
    constexpr int kSize = 40;
    auto* circle = lv_obj_create(parent);
    lv_obj_remove_style_all(circle);
    lv_obj_set_size(circle, kSize, kSize);
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(circle, colour, 0);
    lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
    lv_obj_align(circle, LV_ALIGN_TOP_LEFT, 0, 4);
    lv_obj_clear_flag(circle, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));

    const auto line = [&](const lv_point_precise_t* pts, uint32_t n) {
        auto* l = lv_line_create(circle);
        lv_line_set_points(l, pts, n);
        lv_obj_set_style_line_width(l, 4, 0);
        lv_obj_set_style_line_color(l, ink, 0);
        lv_obj_set_style_line_rounded(l, true, 0);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 0);
    };
    if (ok) {
        static const lv_point_precise_t tick[] = {{11, 21}, {17, 27}, {29, 14}};
        line(tick, 3);
    } else {
        static const lv_point_precise_t stem[] = {{20, 10}, {20, 23}};
        static const lv_point_precise_t dot[] = {{20, 30}, {20, 30.5}};
        line(stem, 2);
        line(dot, 2);
    }
}

} // namespace

EngineSetup::EngineSetup(lv_obj_t* parent, viewmodel::BaseViewModel& view_model,
                         app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {
    // Once, to the 128-character limit, so typing never reallocates and
    // leaves a freed copy of the first characters on the heap (wipe keeps
    // the capacity).
    password_.reserve(129);
}

EngineSetup::~EngineSetup() {
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
    set_password_mode(false);
    service::wipe(password_);
}

void EngineSetup::build() {
    if (core_obj_ || !parent_) {
        return;
    }
    // The walkthrough's card, so the two read as one setup: same size, same
    // place, same type.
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
    lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);

    title_ = lv_label_create(panel_);
    lv_obj_set_style_text_font(title_, or_default(assets_.load_display_font(view::metric::kTextHeading)), 0);
    lv_obj_set_width(title_, 220);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_obj_align(title_, LV_ALIGN_TOP_LEFT, 12, 9);

    badge_ = lv_label_create(panel_);
    lv_obj_set_style_text_font(badge_, or_default(assets_.load_standard_font(11)), 0);
    lv_obj_set_style_radius(badge_, 3, 0);
    lv_obj_set_style_pad_hor(badge_, 6, 0);
    lv_obj_set_style_pad_ver(badge_, 2, 0);
    lv_obj_align(badge_, LV_ALIGN_TOP_RIGHT, -10, 7);

    body_ = lv_obj_create(panel_);
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, kBodyW, kBodyH);
    lv_obj_align(body_, LV_ALIGN_TOP_LEFT, 12, 32);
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
    lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void EngineSetup::show(const eng::Bundle& bundle, eng::Need need) {
    if (!core_obj_) {
        build();
    }
    if (!core_obj_) {
        return;
    }
    bundle_ = bundle;
    need_ = need;

    rows_.clear();
    rows_.push_back({bundle_.package, Item::Download, true});
    here_count_ = 0;
    download_count_ = 0;
    // The engine, then what will download, then what is already here: the
    // list reads in the order things will happen.
    const auto deps = eng::dependency_status(bundle_.depends);
    for (const auto& [name, here] : deps) {
        if (!here) {
            rows_.push_back({name, Item::Download, false});
            ++download_count_;
        }
    }
    for (const auto& [name, here] : deps) {
        if (here) {
            rows_.push_back({name, Item::Here, false});
            ++here_count_;
        }
    }
    needs_password_ = !eng::sudo_without_password();
    password_error_.clear();
    service::wipe(password_);

    go(Page::Overview);
    lv_obj_move_foreground(core_obj_);
    lv_obj_remove_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

bool EngineSetup::visible() const {
    return core_obj_ && lv_obj_is_valid(core_obj_) && !lv_obj_has_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
}

void EngineSetup::close(bool installed) {
    set_password_mode(false);
    service::wipe(password_);
    if (core_obj_ && lv_obj_is_valid(core_obj_)) {
        lv_obj_add_flag(core_obj_, LV_OBJ_FLAG_HIDDEN);
    }
    if (on_close_) {
        on_close_(installed);
    }
}

void EngineSetup::set_password_mode(bool on) {
    platform::set_text_entry(on);
}

void EngineSetup::go(Page page) {
    page_ = page;
    set_password_mode(page == Page::Password);
    render();
}

bool EngineSetup::handle_key(uint32_t key) {
    if (!visible()) {
        return false;
    }
    switch (page_) {
        case Page::Overview:
            if (key == LV_KEY_ENTER) {
                if (needs_password_) {
                    go(Page::Password);
                } else {
                    start_install();
                }
            } else if (key == LV_KEY_ESC) {
                close(false);
            }
            return true;
        case Page::Password:
            if (key == LV_KEY_ENTER) {
                if (!password_.empty()) {
                    start_install();
                }
            } else if (key == LV_KEY_ESC) {
                service::wipe(password_);
                password_error_.clear();
                go(Page::Overview);
            } else if (key == LV_KEY_DEL || key == LV_KEY_BACKSPACE) {
                if (!password_.empty()) {
                    password_.pop_back();
                    render();
                }
            } else if (key >= 0x20 && key <= 0x7e && password_.size() < 128) {
                password_.push_back(static_cast<char>(key));
                password_error_.clear();
                render();
            }
            return true;
        case Page::Working:
            return true;  // apt must not be interrupted; nothing to press
        case Page::Done:
        case Page::Reboot:
            if (key == LV_KEY_ENTER || key == LV_KEY_ESC) {
                close(true);
            }
            return true;
        case Page::Failed:
            if (key == LV_KEY_ENTER) {
                // Back to the start: the dependency list may have changed
                // (Wi-Fi came up, half of them installed before it stopped).
                show(bundle_, need_);
            } else if (key == LV_KEY_ESC) {
                close(false);
            }
            return true;
    }
    return true;
}

// ---------------------------------------------------------------------------
// The install run

void EngineSetup::start_install() {
    said_hello_ = false;
    phase_ = "install";
    percent_ = 0;
    status_ = "Starting the installer";
    result_version_.clear();
    fail_code_.clear();
    fail_text_.clear();
    for (auto& r : rows_) {
        if (r.state != Item::Here) {
            r.state = Item::Download;
        }
    }
    proc_.~Proc();
    new (&proc_) service::Proc();

    std::string error;
    std::string* secret = needs_password_ ? &password_ : nullptr;
    if (!proc_.start(eng::install_command(), secret, error)) {
        service::wipe(password_);
        fail_code_ = "crash";
        fail_text_ = "Could not start the installer: " + error;
        go(Page::Failed);
        return;
    }
    service::wipe(password_);   // start() wiped its copy; this is ours
    go(Page::Working);
    if (!poll_timer_) {
        poll_timer_ = lv_timer_create(poll_cb, 120, this);
    }
}

void EngineSetup::poll_cb(lv_timer_t* timer) {
    auto* self = static_cast<EngineSetup*>(lv_timer_get_user_data(timer));
    if (!self) {
        return;
    }
    const bool alive = self->proc_.poll([self](const std::string& l) { self->on_line(l); });
    if (self->page_ == Page::Working) {
        self->refresh_working();
    }
    if (!alive) {
        lv_timer_delete(self->poll_timer_);
        self->poll_timer_ = nullptr;
        self->finish_run();
    }
}

void EngineSetup::on_line(const std::string& line) {
    using K = eng::Event::Kind;
    const eng::Event e = eng::parse_line(line);
    const bool downloads = download_count_ > 0;
    // One bar for the whole run: the package-list refresh, the downloads and
    // the install each own a slice, and it never moves backwards.
    const auto advance = [&](int lo, int hi, int pct) {
        if (pct < 0) return;
        percent_ = std::max(percent_, lo + (hi - lo) * pct / 100);
    };
    switch (e.kind) {
        case K::Hello:
            said_hello_ = true;
            status_ = "Checking the package";
            break;
        case K::Missing:
            break;
        case K::Step:
            phase_ = e.word;
            if (e.word == "update") {
                status_ = "Refreshing the package list";
            } else if (e.word == "install") {
                status_ = downloads ? "Downloading" : "Installing";
                percent_ = std::max(percent_, downloads ? 10 : 2);
            } else if (e.word == "start") {
                status_ = "Starting the engine";
                percent_ = std::max(percent_, 96);
            }
            break;
        case K::Download:
            if (phase_ == "update") {
                advance(0, 10, e.percent);
            } else {
                status_ = "Downloading";
                advance(10, 45, e.percent);
                for (auto& r : rows_) {
                    if (r.state == Item::Download && !r.engine) r.state = Item::Working;
                }
            }
            break;
        case K::Package: {
            advance(downloads ? 45 : 2, 95, e.percent);
            const bool installed = e.text.rfind("Installed", 0) == 0;
            for (auto& r : rows_) {
                if (r.name != e.word || r.state == Item::Here) continue;
                r.state = installed ? Item::Done : Item::Working;
            }
            if (e.word == bundle_.package && !installed) {
                // Its postinst runs the engine's first boot (the admin
                // password) and can sit here for a minute.
                status_ = e.text.find("onfigur") != std::string::npos
                              ? "Setting up the engine (about a minute)"
                              : "Installing the engine";
            } else if (!installed) {
                status_ = "Installing " + e.word;
            }
            break;
        }
        case K::Done:
            result_version_ = e.word;
            percent_ = 100;
            break;
        case K::Reboot:
            result_version_ = e.word;
            percent_ = 100;
            fail_code_ = "reboot";
            break;
        case K::Fail:
            fail_code_ = e.word;
            fail_text_ = e.text;
            break;
        case K::Other:
            break;
    }
}

void EngineSetup::finish_run() {
    using eng::SudoRefusal;
    const auto refusal = eng::classify_sudo_error(proc_.stderr_text(), proc_.exit_code(), said_hello_);
    if (refusal == SudoRefusal::WrongPassword) {
        password_error_ = "That password did not work. Try again.";
        go(Page::Password);
        return;
    }
    if (refusal == SudoRefusal::NotAllowed) {
        fail_code_ = "sudo";
        go(Page::Failed);
        return;
    }
    if (fail_code_ == "reboot") {
        for (auto& r : rows_) r.state = r.state == Item::Here ? Item::Here : Item::Done;
        go(Page::Reboot);
        return;
    }
    if (!result_version_.empty() && proc_.exit_code() == 0) {
        for (auto& r : rows_) r.state = r.state == Item::Here ? Item::Here : Item::Done;
        go(Page::Done);
        return;
    }
    if (fail_code_.empty()) {
        fail_code_ = "crash";
        std::string err = proc_.stderr_text();
        while (!err.empty() && (err.back() == '\n' || err.back() == ' ')) err.pop_back();
        const auto nl = err.rfind('\n');
        fail_text_ = clip_text(nl == std::string::npos ? err : err.substr(nl + 1));
    }
    go(Page::Failed);
}

// ---------------------------------------------------------------------------
// Drawing

void EngineSetup::render() {
    if (!body_ || !lv_obj_is_valid(body_)) {
        return;
    }
    lv_obj_clean(body_);   // deletes the pulse animations with their objects
    status_label_ = nullptr;
    bar_ = nullptr;
    percent_label_ = nullptr;
    dots_.clear();
    switch (page_) {
        case Page::Overview: render_overview(); break;
        case Page::Password: render_password(); break;
        case Page::Working: render_working(); break;
        default: render_result(); break;
    }
    apply_theme();
}

void EngineSetup::render_overview() {
    const auto p = view::palette(view_model_.is_dark_mode());
    const lv_font_t* f_small = or_default(assets_.load_standard_font(11, app::StandardFontWeight::Regular));
    const lv_font_t* f_tiny = or_default(assets_.load_standard_font(10, app::StandardFontWeight::Regular));
    const lv_font_t* f_tiny_bold = or_default(assets_.load_standard_font(10, app::StandardFontWeight::Bold));

    const bool update = need_ == eng::Need::Update;
    lv_label_set_text(title_, update ? "Update the engine" : "Set up P4wnP1");
    set_progress(0, step_count());

    // The legend is the summary: each mark with its count.
    int x = 0;
    auto* engine_dot = make_dot(body_, x, 4, 7);
    style_dot(engine_dot, true, p.brass);
    auto* engine_text = make_label(body_, f_small, p.text,
                                   update ? "New engine " + shown_version(bundle_.version)
                                          : "The engine", x + 11, 0);
    lv_obj_update_layout(engine_text);
    x += 11 + lv_obj_get_width(engine_text) + 12;

    auto* here_dot = make_dot(body_, x, 4, 7);
    style_dot(here_dot, true, p.success);
    char here[32];
    std::snprintf(here, sizeof(here), "%d here", here_count_);
    auto* here_text = make_label(body_, f_small, p.text, here, x + 11, 0);
    lv_obj_update_layout(here_text);
    x += 11 + lv_obj_get_width(here_text) + 12;

    if (download_count_ > 0) {
        auto* dl_dot = make_dot(body_, x, 4, 7);
        style_dot(dl_dot, false, p.brass);
        char dl[32];
        std::snprintf(dl, sizeof(dl), "%d to add", download_count_);
        make_label(body_, f_small, p.text, dl, x + 11, 0);
    }

    // Every package, three columns.
    constexpr int kTop = 17;
    constexpr int kColW = 92;
    constexpr int kRowH = 11;
    const int rows_per_col = static_cast<int>((rows_.size() + 2) / 3);
    for (size_t i = 0; i < rows_.size(); ++i) {
        const int col = static_cast<int>(i) / rows_per_col;
        const int row = static_cast<int>(i) % rows_per_col;
        const int cx = col * kColW;
        const int cy = kTop + row * kRowH;
        const Row& r = rows_[i];
        auto* d = make_dot(body_, cx, cy + 3, 5);
        if (r.engine) style_dot(d, true, p.brass);
        else if (r.state == Item::Here) style_dot(d, true, p.success);
        else style_dot(d, false, p.brass);
        make_label(body_, r.engine ? f_tiny_bold : f_tiny,
                   r.engine ? p.brass : (r.state == Item::Here ? p.text_secondary : p.text),
                   r.name, cx + 9, cy, kColW - 11);
    }

    set_footer(download_count_ > 0
                                   ? "Enter install (needs Wi-Fi)  Esc not now"
                                   : "Enter install  Esc not now");
}

void EngineSetup::render_password() {
    const auto p = view::palette(view_model_.is_dark_mode());
    const lv_font_t* f_body = or_default(assets_.load_standard_font(12, app::StandardFontWeight::Regular));
    const lv_font_t* f_small = or_default(assets_.load_standard_font(11, app::StandardFontWeight::Regular));
    const lv_font_t* f_value = or_default(assets_.load_standard_font(12, app::StandardFontWeight::Bold));

    lv_label_set_text(title_, "Your password");
    set_progress(1, step_count());

    const std::string user = eng::current_user();
    auto* lead = make_label(body_, f_body, p.text_secondary, "The password for", 0, 0);
    lv_obj_update_layout(lead);
    const int ux = lv_obj_get_width(lead) + 4;
    auto* who = make_label(body_, f_value, p.brass, user.empty() ? "this account" : user, ux, 0,
                           kBodyW - ux);
    lv_obj_set_height(who, lv_font_get_line_height(f_value));   // one line, never two

    // The field: the card's background colour inside a brass outline, a dot
    // per character, a breathing caret.
    constexpr int kFieldY = 24;
    constexpr int kFieldH = 30;
    auto* field = lv_obj_create(body_);
    lv_obj_remove_style_all(field);
    lv_obj_set_size(field, kBodyW, kFieldH);
    lv_obj_align(field, LV_ALIGN_TOP_LEFT, 0, kFieldY);
    lv_obj_set_style_radius(field, 5, 0);
    lv_obj_set_style_bg_color(field, p.background, 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(field, 2, 0);
    lv_obj_set_style_border_color(field, password_error_.empty() ? p.brass : p.error, 0);
    lv_obj_clear_flag(field, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));

    const int shown = std::min<int>(static_cast<int>(password_.size()), kMaxDots);
    int x = 12;
    for (int i = 0; i < shown; ++i) {
        auto* d = make_dot(field, x, (kFieldH - 4) / 2 - 4, 8);
        style_dot(d, true, p.text);
        x += 11;
    }
    if (password_.empty()) {
        auto* hint = make_label(field, f_small, p.text_disabled, "Type it on the keyboard", 12, 0);
        lv_obj_align(hint, LV_ALIGN_LEFT_MID, 14, 0);
    }
    auto* caret = lv_obj_create(field);
    lv_obj_remove_style_all(caret);
    lv_obj_set_size(caret, 2, 16);
    lv_obj_set_style_bg_color(caret, p.brass, 0);
    lv_obj_set_style_bg_opa(caret, LV_OPA_COVER, 0);
    lv_obj_align(caret, LV_ALIGN_LEFT_MID, password_.empty() ? 10 : x, 0);
    pulse(caret, 1000, LV_OPA_TRANSP);

    if (!password_error_.empty()) {
        make_label(body_, f_small, p.error, password_error_, 0, kFieldY + kFieldH + 8, kBodyW);
    } else {
        make_label(body_, f_small, p.text_secondary,
                   "Sent once to sudo to install. Never saved.", 0, kFieldY + kFieldH + 8, kBodyW);
    }
    set_footer(password_.empty() ? "Esc back"
                                                 : "Enter install  Del erase  Esc back");
}

void EngineSetup::render_working() {
    const auto p = view::palette(view_model_.is_dark_mode());
    const lv_font_t* f_value = or_default(assets_.load_standard_font(12, app::StandardFontWeight::Bold));
    const lv_font_t* f_small = or_default(assets_.load_standard_font(11, app::StandardFontWeight::Regular));
    const lv_font_t* f_small_bold = or_default(assets_.load_standard_font(11, app::StandardFontWeight::Bold));
    const lv_font_t* f_tiny = or_default(assets_.load_standard_font(10, app::StandardFontWeight::Regular));
    const lv_font_t* f_tiny_bold = or_default(assets_.load_standard_font(10, app::StandardFontWeight::Bold));

    lv_label_set_text(title_, need_ == eng::Need::Update ? "Updating the engine" : "Installing");
    set_progress(step_count() - 1, step_count());

    status_label_ = make_label(body_, f_value, p.text, status_, 0, 0, kBodyW - 44);
    percent_label_ = make_label(body_, f_small_bold, p.brass, "0%", 0, 1);
    lv_obj_set_width(percent_label_, 40);
    lv_obj_set_style_text_align(percent_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(percent_label_, LV_ALIGN_TOP_RIGHT, 0, 1);

    bar_ = lv_bar_create(body_);
    lv_obj_set_size(bar_, kBodyW, 6);
    lv_obj_align(bar_, LV_ALIGN_TOP_LEFT, 0, 20);
    lv_bar_set_range(bar_, 0, 100);
    lv_obj_set_style_radius(bar_, 3, 0);
    lv_obj_set_style_radius(bar_, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_, p.border, 0);
    lv_obj_set_style_bg_opa(bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar_, p.brass, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_anim_duration(bar_, 400, 0);
    lv_bar_set_value(bar_, percent_, LV_ANIM_OFF);

    // What is being installed, two columns: the engine and whatever has to
    // download. The packages already here are one line at the foot.
    std::vector<size_t> active;
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].state != Item::Here) active.push_back(i);
    }
    constexpr int kTop = 36;
    constexpr int kRowH = 12;
    constexpr int kMaxRows = 3;
    constexpr int kColW = 138;
    const size_t limit = std::min<size_t>(active.size(), kMaxRows * 2);
    for (size_t k = 0; k < limit; ++k) {
        const size_t i = active[k];
        const int cx = static_cast<int>(k / kMaxRows) * kColW;
        const int cy = kTop + static_cast<int>(k % kMaxRows) * kRowH;
        auto* d = make_dot(body_, cx, cy + 3, 6);
        dots_.emplace_back(d, i);
        make_label(body_, rows_[i].engine ? f_tiny_bold : f_tiny,
                   rows_[i].engine ? p.brass : p.text, rows_[i].name, cx + 10, cy, kColW - 14);
    }
    if (active.size() > limit) {
        char more[32];
        std::snprintf(more, sizeof(more), "+%zu more", active.size() - limit);
        make_label(body_, f_tiny, p.text_secondary, more, kColW, kTop + (kMaxRows - 1) * kRowH);
    }
    char here[64];
    std::snprintf(here, sizeof(here), "%d package%s already on the device.", here_count_,
                  here_count_ == 1 ? "" : "s");
    make_label(body_, f_small, p.text_secondary, here, 0, kTop + kMaxRows * kRowH + 6, kBodyW);
    set_footer("Keep the device on until it finishes.");
    refresh_working();
}

void EngineSetup::refresh_working() {
    if (!bar_ || !lv_obj_is_valid(bar_)) {
        return;
    }
    const auto p = view::palette(view_model_.is_dark_mode());
    lv_label_set_text(status_label_, status_.c_str());
    if (lv_bar_get_value(bar_) != percent_) {
        lv_bar_set_value(bar_, percent_, LV_ANIM_ON);
    }
    char pct[8];
    std::snprintf(pct, sizeof(pct), "%d%%", percent_);
    lv_label_set_text(percent_label_, pct);
    for (auto& [dot, i] : dots_) {
        const Item s = rows_[i].state;
        const bool was_pulsing = lv_anim_get(dot, pulse_cb) != nullptr;
        if (s == Item::Working) {
            style_dot(dot, true, p.brass);
            if (!was_pulsing) pulse(dot, 900, LV_OPA_30);
        } else {
            if (was_pulsing) {
                lv_anim_delete(dot, pulse_cb);
                lv_obj_set_style_opa(dot, LV_OPA_COVER, 0);
            }
            if (s == Item::Done) style_dot(dot, true, p.success);
            else style_dot(dot, false, p.text_disabled);
        }
    }
}

void EngineSetup::render_result() {
    const auto p = view::palette(view_model_.is_dark_mode());
    const lv_font_t* f_head = or_default(assets_.load_standard_font(13, app::StandardFontWeight::Bold));
    const lv_font_t* f_body = or_default(assets_.load_standard_font(12, app::StandardFontWeight::Regular));
    const lv_font_t* f_small = or_default(assets_.load_standard_font(11, app::StandardFontWeight::Regular));
    show_word_badge();
    lv_label_set_text(badge_, page_ == Page::Failed ? "STOPPED" : "DONE");
    constexpr int kTextX = 54;
    constexpr int kTextW = kBodyW - kTextX;

    if (page_ == Page::Done) {
        lv_label_set_text(title_, need_ == eng::Need::Update ? "Engine updated" : "P4wnP1 is ready");
        make_result_mark(body_, true, p.success, p.surface);
        auto* head = make_label(body_, f_head, p.text, "The engine is running", kTextX, 6, kTextW);
        auto* ver = make_label(body_, f_small, p.text_secondary,
                               "Version " + shown_version(result_version_), kTextX, below(head, 2), kTextW);
        make_wrapped(body_, f_body, p.text,
                     need_ == eng::Need::Update ? "Everything you set up is kept."
                                                : "Next, a short tour of the device.",
                     kTextX, below(ver, 10), kTextW);
        set_footer("Enter continue");
        return;
    }
    if (page_ == Page::Reboot) {
        lv_label_set_text(title_, "Almost there");
        make_result_mark(body_, true, p.brass, p.surface);
        auto* head = make_label(body_, f_head, p.text, "The engine is installed", kTextX, 6, kTextW);
        make_wrapped(body_, f_body, p.text,
                     "Restart the Cardputer once to switch on its USB port. It starts by itself after that.",
                     kTextX, below(head, 6), kTextW);
        set_footer("Enter close");
        return;
    }
    lv_label_set_text(title_, "Setup did not finish");
    make_result_mark(body_, false, p.error, p.surface);
    const eng::Failure why = eng::explain_failure(fail_code_, fail_text_);
    auto* head = make_label(body_, f_head, p.text, why.headline, kTextX, 6, kTextW);
    auto* advice = make_wrapped(body_, f_body, p.text, why.advice, kTextX, below(head, 4), kTextW);
    make_label(body_, f_small, p.text_disabled, "Log: /var/log/p4wnp1_panel-engine-install.log",
               0, std::max(below(advice, 6), 52), kBodyW);
    set_footer("Enter try again  Esc not now");
}

void EngineSetup::apply_theme() {
    if (!panel_) {
        return;
    }
    const auto c = view::palette(view_model_.is_dark_mode());
    lv_obj_set_style_bg_color(panel_, c.surface, 0);
    lv_obj_set_style_border_color(panel_, c.border, 0);
    lv_obj_set_style_shadow_color(panel_, lv_color_black(), 0);
    lv_obj_set_style_text_color(title_, c.text, 0);
    const lv_color_t badge_colour = page_ == Page::Failed ? c.error
                                    : (page_ == Page::Done ? c.success : c.brass);
    lv_obj_set_style_bg_color(badge_, badge_colour, 0);
    lv_obj_set_style_bg_opa(badge_, LV_OPA_20, 0);
    lv_obj_set_style_text_color(badge_, badge_colour, 0);
    set_footer(footer_spec_);
    if (!lv_obj_has_flag(rank_box_, LV_OBJ_FLAG_HIDDEN)) set_progress(progress_, progress_count_);
}

void EngineSetup::theme_observer_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<EngineSetup*>(lv_observer_get_user_data(observer));
    if (self && self->visible()) {
        self->render();
    } else if (self) {
        self->apply_theme();
    }
}

} // namespace view::widgets

namespace view::widgets {

void EngineSetup::set_footer(const std::string& spec) {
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

void EngineSetup::set_progress(int index, int count) {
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

void EngineSetup::show_word_badge() {
    if (rank_box_ && lv_obj_is_valid(rank_box_)) {
        lv_obj_add_flag(rank_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (badge_ && lv_obj_is_valid(badge_)) {
        lv_obj_remove_flag(badge_, LV_OBJ_FLAG_HIDDEN);
    }
}

} // namespace view::widgets
