/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "payloads_screen.h"

#include "asset_manager.h"
#include "bindings.h"
#include "redact.h"
#include "input_activity.h"
#include "rpc_client.h"
#include "hidscript.h"
#include "script_names.h"
#include "token_source.h"
#include "usb_link.h"
#include "board.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace screen {
namespace {

std::string token_path() {
    return service::default_token_path();
}

// Listed once per screen build rather than per render: a render happens on
// every cursor move and the list does not change under the operator's thumb.
std::vector<std::string> g_payloads;
std::string g_message;
bool g_message_is_warning = false;
int g_running_jobs = 0;
int g_bash_script_count = 0;

// Set once this page has a list worth drawing without a fetch.
bool g_loaded = false;

// The library filter. g_filter is the query the operator is typing; g_view is
// the indices into g_payloads that match it, in order. The cursor indexes
// g_view, so everything downstream -- run, inspect, count -- resolves through
// it, and an empty filter leaves g_view listing every payload.
std::string g_filter;
bool g_filter_open = false;
std::vector<int> g_view;

void rebuild_view() {
    g_view = service::filter_names(g_payloads, g_filter);
}

// The g_payloads index the filtered cursor points at, or -1 when the filtered
// list is empty (a query matching nothing) or the cursor is out of range.
int payload_index_at(int cursor) {
    if (cursor < 0 || cursor >= static_cast<int>(g_view.size())) {
        return -1;
    }
    return g_view[static_cast<std::size_t>(cursor)];
}

// The Inspector reads the selected payload off disk and summarises it. Cached
// by name so the file is read once per selection, never on a bare redraw (a
// link-timer tick or a theme change must not re-read the device).
service::PayloadSummary g_summary;
std::string g_summary_for;
bool g_summary_ready = false;

const service::PayloadSummary& ensure_summary(int cursor) {
    const int idx = payload_index_at(cursor);
    if (idx < 0) {
        g_summary = {};
        g_summary_for.clear();
        g_summary_ready = true;
        return g_summary;
    }
    const std::string& name = g_payloads[static_cast<std::size_t>(idx)];
    if (!g_summary_ready || name != g_summary_for) {
        const std::string src = service::read_stored_script(name, service::hidscript_dir());
        g_summary = service::summarize(src);  // src empty -> summary.ok == false
        g_summary_for = name;
        g_summary_ready = true;
    }
    return g_summary;
}

// The Rehearsal (deploy_state 6): the selected payload played on screen, one
// action at a time, with nothing attached. The timeline is read off disk once
// and cached by name, exactly like the summary; g_rehearse_pos walks it,
// advanced by rehearsal_timer_ while g_rehearse_playing. g_rehearse_return is
// the state Esc falls back to -- the list, or the Inspector it was opened from.
std::vector<service::RehearsalStep> g_steps;
std::string g_steps_for;
bool g_steps_ready = false;
int g_rehearse_pos = 0;
int g_rehearse_elapsed_ms = 0;
bool g_rehearse_playing = false;
int g_rehearse_return = 0;

const std::vector<service::RehearsalStep>& ensure_timeline(int cursor) {
    const int idx = payload_index_at(cursor);
    if (idx < 0) {
        g_steps.clear();
        g_steps_for.clear();
        g_steps_ready = true;
        return g_steps;
    }
    const std::string& name = g_payloads[static_cast<std::size_t>(idx)];
    if (!g_steps_ready || name != g_steps_for) {
        const std::string src = service::read_stored_script(name, service::hidscript_dir());
        g_steps = service::rehearse(src);
        g_steps_for = name;
        g_steps_ready = true;
        g_rehearse_pos = 0;
        g_rehearse_elapsed_ms = 0;
    }
    return g_steps;
}

// How long to DISPLAY a step while playing. Fast keystrokes get a readable
// floor; a long wait is compressed so a demo never freezes -- but the step
// still shows its TRUE duration and the timeline bar still runs on true time,
// so nothing is misstated, only paced for the eye.
constexpr int kRehearseTickMs = 70;
int rehearse_dwell_ms(const service::RehearsalStep& s) {
    constexpr int kMin = 320;
    constexpr int kMax = 900;
    int d = s.dur_ms;
    if (d < kMin) {
        d = kMin;
    }
    if (d > kMax) {
        d = kMax;
    }
    return d;
}

// Which flagged behaviour to surface first at the moment of firing: the one
// that most changes what "yes" means.
int danger_rank(service::DangerFlag::Kind k) {
    switch (k) {
        case service::DangerFlag::Kind::Destructive: return 6;
        case service::DangerFlag::Kind::CredAccess:  return 5;
        case service::DangerFlag::Kind::AvTamper:    return 4;
        case service::DangerFlag::Kind::Persistence: return 3;
        case service::DangerFlag::Kind::DownloadExec:return 2;
        case service::DangerFlag::Kind::EncodedExec: return 1;
    }
    return 0;
}

const service::DangerFlag& top_danger(const service::PayloadSummary& s) {
    const service::DangerFlag* best = &s.dangers[0];
    for (const auto& d : s.dangers) {
        if (danger_rank(d.kind) > danger_rank(best->kind)) {
            best = &d;
        }
    }
    return *best;
}

bool severe(service::DangerFlag::Kind k) {
    return k == service::DangerFlag::Kind::Destructive ||
           k == service::DangerFlag::Kind::CredAccess;
}

// The Inspector: what a payload will do, read without running it. Replaces the
// list while it is open (deploy_state 5); Enter goes on to the Run confirm.
void draw_inspector(lv_obj_t* content, app::AssetManager& assets, const view::ThemePalette& p,
                    const std::string& name, const service::PayloadSummary& s) {
    using namespace view;
    const board::Type t = board::type(assets);
    const int w = kScreenWidth - metric::kGutter * 2;

    board::caption(content, "INSPECT", t, p, metric::kGutter, 4);
    board::line(content, name.c_str(), t.mono, p.text_secondary, metric::kGutter + 74, 5,
                w - 74);
    board::rule(content, metric::kGutter, 18, w, p.border);

    if (!s.ok) {
        board::line(content, "Couldn't read this payload off the device.", t.text,
                    p.text_secondary, metric::kGutter, 28, w);
        board::line(content, "The file may be missing or unreadable.", t.note, p.text_disabled,
                    metric::kGutter, 44, w);
        return;  // the page's nav bar carries Esc back
    }

    board::line(content, s.title.empty() ? name.c_str() : s.title.c_str(), t.strong, p.text,
                metric::kGutter, 24, w);

    // @desc, when the author wrote one: a single dot-truncated line under the
    // title. It shifts the facts/behaviour block down and the danger list then
    // shows two rather than three -- the purpose plus the top (most severe)
    // dangers and an honest "+N more" brief better than three with no context.
    const bool has_desc = !s.description.empty();
    if (has_desc) {
        board::line(content, s.description.c_str(), t.note, p.text_secondary,
                    metric::kGutter, 38, w);
    }
    const int y_facts    = has_desc ? 52 : 40;
    const int y_rule     = y_facts + 16;
    const int y_body     = y_rule + 5;
    const int danger_cap = has_desc ? 2 : 3;

    std::string facts;
    if (!s.category.empty() && s.category != "Uncategorised") {
        facts = s.category + " / ";
    }
    facts += s.target_os.empty() ? "target unknown" : s.target_os;
    // Layout is always stated: an unset layout is a real footgun -- the payload
    // types with the device default and can mis-key on the target -- so show
    // "no layout", never silently omit it.
    facts += s.layout.empty() ? " / no layout" : " / layout " + s.layout;
    facts += " / " + std::to_string(s.keystrokes) + " keys";
    if (s.est_runtime_ms > 0) {
        facts += " / ~" + std::to_string((s.est_runtime_ms + 999) / 1000) + "s";
    }
    if (s.unresolved_lines > 0) {
        facts += " / " + std::to_string(s.unresolved_lines) + " line";
        facts += s.unresolved_lines == 1 ? " not read" : "s not read";
    }
    board::line(content, facts.c_str(), t.note, p.text_secondary, metric::kGutter, y_facts, w);

    board::rule(content, metric::kGutter, y_rule, w, p.border);

    if (s.dangers.empty()) {
        board::piece(content, metric::kGutter, y_body + 4, 6, board::Piece::Live, p);
        board::text(content, "No flagged behaviour.", t.text, p.success,
                    metric::kGutter + 12, y_body);
        // Nothing the payload *does* is flagged -- but if it pins no keyboard
        // layout it can still mis-key on the target, worth saying while the
        // behaviour lens is otherwise clear.
        if (s.layout.empty()) {
            board::line(content, "No layout pinned - may mis-key on the target.",
                        t.note, p.warning, metric::kGutter + 12, y_body + 14, w - 12);
        }
    }
    else {
        const int total = static_cast<int>(s.dangers.size());
        const int shown = total > danger_cap ? danger_cap : total;
        int y = y_body;
        for (int i = 0; i < shown; ++i) {
            const service::DangerFlag& d = s.dangers[static_cast<std::size_t>(i)];
            board::piece(content, metric::kGutter, y + 4, 6,
                         severe(d.kind) ? board::Piece::Fault : board::Piece::Waiting, p);
            char row[80];
            std::snprintf(row, sizeof(row), "%s  (line %d)", d.plain.c_str(), d.line);
            board::line(content, row, t.text, severe(d.kind) ? p.error : p.warning,
                        metric::kGutter + 12, y, w - 12);
            y += 14;
        }
        if (total > shown) {
            char more[32];
            std::snprintf(more, sizeof(more), "+%d more flagged", total - shown);
            board::line(content, more, t.note, p.text_disabled, metric::kGutter + 12, y, w - 12);
        }
    }
    // No key hints here: the page's own nav bar already shows Enter/Esc/Tab.
}

// The Rehearsal: the selected payload replayed on screen, nothing attached.
// Everything it draws comes from the pure timeline; the screen only paces it
// (rehearse_dwell_ms) and shows where it is. The chess-clock timeline bar runs
// on TRUE time, so a long wait visibly holds the bar even as the dwell is
// compressed for the eye.
void draw_rehearsal(lv_obj_t* content, app::AssetManager& assets, const view::ThemePalette& p,
                    const std::string& name,
                    const std::vector<service::RehearsalStep>& steps, int pos, bool playing) {
    using namespace view;
    const board::Type t = board::type(assets);
    const int w = kScreenWidth - metric::kGutter * 2;

    const auto right_label = [&](const char* s, const lv_font_t* font, lv_color_t col, int y) {
        auto* l = lv_label_create(content);
        lv_label_set_text(l, s);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, col, 0);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -metric::kGutter, y);
        return l;
    };

    board::caption(content, "REHEARSE", t, p, metric::kGutter, 4);
    // The reassurance IS the mode: it is safe to watch, because nothing is
    // plugged into the host while it plays.
    right_label("nothing attached", t.note, p.success, 5);
    board::rule(content, metric::kGutter, 18, w, p.border);

    if (steps.empty()) {
        board::line(content, name.empty() ? "Nothing to play." : "Nothing to play here.",
                    t.text, p.text_secondary, metric::kGutter, 30, w);
        board::line(content, "Every action is built at runtime; the Inspector counts them.",
                    t.note, p.text_disabled, metric::kGutter, 46, w);
        return;
    }

    const int n = static_cast<int>(steps.size());
    if (pos < 0) {
        pos = 0;
    }
    if (pos > n - 1) {
        pos = n - 1;
    }
    const service::RehearsalStep& s = steps[static_cast<std::size_t>(pos)];

    // --- the current action, large ------------------------------------------
    const char* kind = "";
    lv_color_t kind_tone = p.brass;
    switch (s.kind) {
        case service::RehearsalStep::Kind::Type:   kind = "TYPES";   kind_tone = p.brass; break;
        case service::RehearsalStep::Kind::Press:  kind = "PRESSES"; kind_tone = p.brass; break;
        case service::RehearsalStep::Kind::Delay:  kind = "WAITS";   kind_tone = p.text_secondary; break;
        case service::RehearsalStep::Kind::Layout: kind = "LAYOUT";  kind_tone = p.text_secondary; break;
    }
    board::text(content, kind, t.caps, s.resolved ? kind_tone : p.text_disabled, metric::kGutter, 26);
    {
        char ln[16];
        std::snprintf(ln, sizeof(ln), "line %d", s.line);
        right_label(ln, t.note, p.text_disabled, 26);
    }

    std::string body;
    const lv_font_t* body_font = t.mono;
    lv_color_t body_tone = p.text;
    if (!s.resolved) {
        body = (s.kind == service::RehearsalStep::Kind::Delay)  ? "a computed wait"
             : (s.kind == service::RehearsalStep::Kind::Press)  ? "a computed key"
                                                                : "text built at runtime";
        body_font = t.text;
        body_tone = p.text_disabled;
    }
    else {
        switch (s.kind) {
            case service::RehearsalStep::Kind::Type:
                // The one field that can carry a secret: hide it under redaction,
                // the same rule the Status addresses follow for a screenshot.
                body = service::redaction_enabled() ? std::string("<text hidden>") : s.text;
                break;
            case service::RehearsalStep::Kind::Press:
                body = s.text;
                break;
            case service::RehearsalStep::Kind::Layout:
                body = "keyboard -> " + s.text;
                body_font = t.text;
                break;
            case service::RehearsalStep::Kind::Delay: {
                char d[24];
                if (s.dur_ms >= 1000) {
                    std::snprintf(d, sizeof(d), "%.1f s", s.dur_ms / 1000.0);
                }
                else {
                    std::snprintf(d, sizeof(d), "%d ms", s.dur_ms);
                }
                body = d;
                body_font = t.text;
                break;
            }
        }
    }
    board::line(content, body.c_str(), body_font, body_tone, metric::kGutter, 40, w);

    // --- the timeline bar: true-time progress through the whole payload -----
    const int total_ms = steps.back().at_ms + steps.back().dur_ms;
    long fill_to = static_cast<long>(s.at_ms) + s.dur_ms;
    int fill_w = (total_ms > 0) ? static_cast<int>(static_cast<long>(w) * fill_to / total_ms)
                                : w * (pos + 1) / n;
    if (fill_w < 2) {
        fill_w = 2;
    }
    if (fill_w > w) {
        fill_w = w;
    }
    board::rule(content, metric::kGutter, 64, w, p.border, 3);       // the track
    board::rule(content, metric::kGutter, 64, fill_w, p.brass, 3);   // played so far

    // --- readouts: where we are, by step and by the clock -------------------
    char step_read[24];
    std::snprintf(step_read, sizeof(step_read), "step %d of %d", pos + 1, n);
    board::text(content, step_read, t.note, p.text_secondary, metric::kGutter, 72);

    char time_read[28];
    if (total_ms >= 1000 || s.at_ms >= 1000) {
        std::snprintf(time_read, sizeof(time_read), "%.1f / %.1f s", s.at_ms / 1000.0, total_ms / 1000.0);
    }
    else {
        std::snprintf(time_read, sizeof(time_read), "%d / %d ms", s.at_ms, total_ms);
    }
    right_label(time_read, t.note, p.text_secondary, 72);

    // --- transport: state, and the keys the page's nav bar does not carry ---
    const char* status = playing ? "PLAYING" : (pos >= n - 1 ? "DONE" : "PAUSED");
    const lv_color_t status_tone = playing ? p.success : (pos >= n - 1 ? p.text_secondary : p.warning);
    board::text(content, status, t.caps, status_tone, metric::kGutter, 90);
    right_label("Space: play   Arrows: step", t.note, p.text_disabled, 90);
}

} // namespace

int payload_count() {
    return static_cast<int>(g_view.size());
}

bool payload_filter_open() {
    return g_filter_open;
}

void open_payload_filter(viewmodel::BaseViewModel& view_model) {
    if (g_payloads.empty()) {
        return;  // nothing to filter
    }
    g_filter_open = true;
    rebuild_view();
    view_model.set_gadget_cursor(0);
    view_model.notify_deploy_state();  // force a redraw: the filter is not a subject
}

void close_payload_filter(viewmodel::BaseViewModel& view_model, bool keep_query) {
    g_filter_open = false;
    if (!keep_query) {
        g_filter.clear();
        rebuild_view();
    }
    view_model.set_gadget_cursor(0);
    view_model.notify_deploy_state();
}

void payload_filter_append(char c, viewmodel::BaseViewModel& view_model) {
    g_filter.push_back(c);
    rebuild_view();
    view_model.set_gadget_cursor(0);  // a narrower list starts from the top
    view_model.notify_deploy_state();
}

void payload_filter_backspace(viewmodel::BaseViewModel& view_model) {
    if (!g_filter.empty()) {
        g_filter.pop_back();
        rebuild_view();
        view_model.set_gadget_cursor(0);
        view_model.notify_deploy_state();
    }
    else {
        // Backspace on an empty query leaves the filter, the same key twice:
        // one to empty it, one to dismiss it.
        close_payload_filter(view_model, false);
    }
}

void open_rehearsal(viewmodel::BaseViewModel& view_model) {
    const int cursor = view_model.gadget_cursor();
    const auto& steps = ensure_timeline(cursor);
    g_rehearse_return = view_model.deploy_state();  // the list, or the Inspector
    g_rehearse_pos = 0;
    g_rehearse_elapsed_ms = 0;
    g_rehearse_playing = !steps.empty();            // a readable payload auto-plays
    view_model.set_deploy_state(6);                 // notifies -> render()
}

void close_rehearsal(viewmodel::BaseViewModel& view_model) {
    g_rehearse_playing = false;
    // Fall back to where it was opened from (0 the list, 5 the Inspector); never
    // 6, so a stale return can only ever leave the operator on the list.
    view_model.set_deploy_state(g_rehearse_return == 5 ? 5 : 0);
}

void rehearsal_toggle_play(viewmodel::BaseViewModel& view_model) {
    if (g_steps.empty()) {
        return;
    }
    const int last = static_cast<int>(g_steps.size()) - 1;
    if (!g_rehearse_playing && g_rehearse_pos >= last) {
        g_rehearse_pos = 0;  // paused at the end: play again from the top
    }
    g_rehearse_playing = !g_rehearse_playing;
    g_rehearse_elapsed_ms = 0;
    view_model.notify_deploy_state();
}

void rehearsal_step(viewmodel::BaseViewModel& view_model, int delta) {
    if (g_steps.empty()) {
        return;
    }
    g_rehearse_playing = false;  // taking the wheel pauses playback
    const int last = static_cast<int>(g_steps.size()) - 1;
    int p = g_rehearse_pos + delta;
    if (p < 0) {
        p = 0;
    }
    if (p > last) {
        p = last;
    }
    g_rehearse_pos = p;
    g_rehearse_elapsed_ms = 0;
    view_model.notify_deploy_state();
}

void run_selected_payload(viewmodel::BaseViewModel& view_model) {
    const int32_t cursor = view_model.gadget_cursor();
    const int idx = payload_index_at(static_cast<int>(cursor));
    if (idx < 0) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(service::engine_endpoint(), token_path());
    client.set_timeout_ms(6000);  // covers the start, never the script
    const service::RunOutcome out = client.run_payload(g_payloads[static_cast<std::size_t>(idx)]);

    if (out.ok) {
        // Say where the keystrokes are going, because the engine cannot: it
        // accepts a job whether or not any computer is listening.
        const service::UsbLink link = service::read_usb_link();
        const bool listening = link == service::UsbLink::Connected;
        char buf[96];
        if (listening) {
            std::snprintf(buf, sizeof(buf), "Job %d started: typing into the computer.", out.job_id);
        }
        else if (link == service::UsbLink::Silent) {
            std::snprintf(buf, sizeof(buf), "Job %d started; computer unplugged or asleep.", out.job_id);
        }
        else if (link == service::UsbLink::Unconfirmed) {
            std::snprintf(buf, sizeof(buf), "Job %d started; can't confirm a computer.", out.job_id);
        }
        else {
            std::snprintf(buf, sizeof(buf), "Job %d started, but no computer is connected.", out.job_id);
        }
        g_message = buf;
        g_message_is_warning = !listening;
        ++g_running_jobs;
        view_model.set_deploy_state(3);
    }
    else {
        g_message = out.error;
        g_message_is_warning = false;
        view_model.set_deploy_state(4);
    }
}

void cancel_all_payloads(viewmodel::BaseViewModel& view_model) {
    service::RpcClient client(service::engine_endpoint(), token_path());
    client.set_timeout_ms(4000);
    // One call, not two: asking twice would both double the work and risk
    // the message and the state disagreeing about what happened.
    const bool stopped = client.cancel_all_jobs();
    g_message = stopped ? "Stopped. Nothing is typing now."
                        : "Could not stop the running jobs.";
    g_message_is_warning = false;
    if (stopped) {
        g_running_jobs = 0;
    }
    view_model.set_deploy_state(stopped ? 3 : 4);
}

PayloadsScreen::PayloadsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

PayloadsScreen::~PayloadsScreen() {
    if (link_timer_) {
        lv_timer_delete(link_timer_);
        link_timer_ = nullptr;
    }
    if (rehearsal_timer_) {
        lv_timer_delete(rehearsal_timer_);
        rehearsal_timer_ = nullptr;
    }
}

void PayloadsScreen::link_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<PayloadsScreen*>(lv_timer_get_user_data(timer));
    if (self && static_cast<int>(service::read_usb_link()) != self->shown_link_) {
        self->render();
    }
}

// Drives the Rehearsal while it plays: it is the one screen timer that advances
// state on its own. Ticks fast; only moves to the next step once the current
// one has shown for its (compressed) dwell, and only then redraws. Idle unless
// the page is rehearsing and playing, so it costs a branch the rest of the time.
void PayloadsScreen::rehearsal_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<PayloadsScreen*>(lv_timer_get_user_data(timer));
    if (!self || self->view_model().deploy_state() != 6 || !g_rehearse_playing) {
        return;
    }
    const int last = static_cast<int>(g_steps.size()) - 1;
    if (last < 0) {
        g_rehearse_playing = false;
        return;
    }
    if (g_rehearse_pos >= last) {
        g_rehearse_playing = false;  // reached the end: stop, do not loop
        self->render();              // redraw once to show DONE
        return;
    }
    g_rehearse_elapsed_ms += kRehearseTickMs;
    if (g_rehearse_elapsed_ms >= rehearse_dwell_ms(g_steps[static_cast<std::size_t>(g_rehearse_pos)])) {
        g_rehearse_elapsed_ms = 0;
        ++g_rehearse_pos;
        if (g_rehearse_pos >= last) {
            g_rehearse_pos = last;
            g_rehearse_playing = false;
        }
        self->render();
    }
}

void PayloadsScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<PayloadsScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void PayloadsScreen::build_content(lv_obj_t* content) {
    content_ = content;

    service::RpcClient client(service::engine_endpoint(), token_path());
    // Entering a page must not block on the engine: Tab rebuilds the screen,
    // and these three calls used to run while the key was still being handled.
    // Everything they fill is a file-static that outlives the screen, so a
    // page seen before draws from the last visit and refreshes when the
    // operator settles.
    if (!service::skip_entry_fetch(g_loaded)) {
        client.set_timeout_ms(1500);
        g_payloads = client.list_payloads();
        const service::StatusSnapshot s = client.fetch_status();
        g_running_jobs = s.jobs_running;
        const service::Listing bash = client.list_bash_scripts();
        g_bash_script_count = bash.ok ? static_cast<int>(bash.items.size()) : 0;
        g_loaded = true;
    }
    g_summary_ready = false;  // re-read the selected payload on the next Inspect
    // A fresh visit never lands mid-rehearsal: the timeline re-reads on demand
    // and playback starts stopped at the top.
    g_steps_ready = false;
    g_rehearse_playing = false;
    g_rehearse_pos = 0;
    g_rehearse_elapsed_ms = 0;
    // The filter is a fresh start on each visit; the view always reflects the
    // list just fetched (or the one carried over).
    g_filter.clear();
    g_filter_open = false;
    rebuild_view();

    // Reuse the Cable screen's cursor: only one list is ever on screen, and a
    // second cursor subject would be a second thing to keep in step.
    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    render();
    link_timer_ = lv_timer_create(link_timer_cb, service::kUsbLinkPollMs, this);
    rehearsal_timer_ = lv_timer_create(rehearsal_timer_cb, kRehearseTickMs, this);
}

void PayloadsScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);

    // Read once per draw, before any early return, so the link timer knows
    // what is on screen and does not redraw an unchanged page.
    const service::UsbLink link = service::read_usb_link();
    shown_link_ = static_cast<int>(link);

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const int32_t cursor = view_model().gadget_cursor();
    const int32_t state = view_model().deploy_state();

    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    if (g_payloads.empty()) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, "No HID payloads");
        lv_obj_set_style_text_font(none, face(f_value), 0);
        lv_obj_set_style_text_color(none, p.text_secondary, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 6);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why, "Either the service is not answering, or it has none stored.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 25);

        if (g_bash_script_count > 0) {
            char bash[40];
            std::snprintf(bash, sizeof(bash), "%d bash script%s on the device", g_bash_script_count, g_bash_script_count == 1 ? "" : "s");
            auto* b = lv_label_create(content_);
            lv_label_set_text(b, bash);
            lv_obj_set_style_text_font(b, face(f_note), 0);
            lv_obj_set_style_text_color(b, p.text_disabled, 0);
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, metric::kGutter, 50);
        }
        return;
    }

    // Inspector (deploy_state 5): what the selected payload will do, read off
    // disk and parsed locally, without running it. It replaces the list while
    // open; Enter goes on to the Run confirm, N/Esc close it.
    if (state == 5) {
        int c = cursor;
        if (c < 0) {
            c = 0;
        }
        if (c >= static_cast<int>(g_view.size())) {
            c = static_cast<int>(g_view.size()) - 1;
        }
        const int idx = payload_index_at(c);
        const std::string nm =
            idx >= 0 ? g_payloads[static_cast<std::size_t>(idx)] : std::string();
        draw_inspector(content_, assets(), p, nm, ensure_summary(c));
        return;
    }

    // Rehearsal (deploy_state 6): the selected payload replayed on screen, one
    // action at a time, with nothing attached. The timeline is cached by name
    // (ensure_timeline), so a redraw mid-playback does not re-read the device.
    if (state == 6) {
        const int idx = payload_index_at(cursor);
        const std::string nm =
            idx >= 0 ? g_payloads[static_cast<std::size_t>(idx)] : std::string();
        const std::vector<service::RehearsalStep>& steps = ensure_timeline(cursor);
        draw_rehearsal(content_, assets(), p, nm, steps, g_rehearse_pos, g_rehearse_playing);
        return;
    }

    // --- header: position (or the live filter), and what is attached -------
    const int count = static_cast<int>(g_view.size());
    const int total = static_cast<int>(g_payloads.size());

    if (g_filter_open) {
        // The filter is being typed: show it, with a caret, where the position
        // caption normally sits. Set in the mono, since it is literal text.
        auto* q = lv_label_create(content_);
        const std::string shown = g_filter.empty() ? std::string("/ type to filter")
                                                    : "/ " + g_filter + "_";
        lv_label_set_text(q, shown.c_str());
        lv_obj_set_style_text_font(q, view::board::type(assets()).mono, 0);
        lv_obj_set_style_text_color(q, g_filter.empty() ? p.text_disabled : p.brass, 0);
        lv_obj_set_width(q, kScreenWidth - (metric::kGutter * 2) - 56);
        lv_label_set_long_mode(q, LV_LABEL_LONG_DOT);
        lv_obj_align(q, LV_ALIGN_TOP_LEFT, metric::kGutter, 4);
    }
    else {
        char head[48];
        std::snprintf(head, sizeof(head), "Payload %d of %d", count > 0 ? cursor + 1 : 0, count);
        view::board::caption(content_, head, view::board::type(assets()), p, metric::kGutter, 4);
    }

    // Top right: while filtering, how many match; with a filter applied, the
    // query itself; otherwise whether anything can receive a payload and what
    // is already running (a missing computer outranks a running count).
    {
        char right[40] = "";
        lv_color_t tone = p.brass;
        if (g_filter_open) {
            std::snprintf(right, sizeof(right), "%d of %d", count, total);
            tone = count > 0 ? p.brass : p.warning;
        }
        else if (!g_filter.empty()) {
            std::snprintf(right, sizeof(right), "/%s", g_filter.c_str());
            tone = p.brass;
        }
        else if (link != service::UsbLink::Connected) {
            std::snprintf(right, sizeof(right), "%s", service::usb_link_summary(link));
            tone = p.warning;
        }
        else if (g_running_jobs > 0) {
            std::snprintf(right, sizeof(right), "%d running", g_running_jobs);
        }
        else {
            std::snprintf(right, sizeof(right), "computer connected");
            tone = p.success;
        }
        auto* j = lv_label_create(content_);
        lv_label_set_text(j, right);
        lv_obj_set_style_text_font(j, face(f_note), 0);
        lv_obj_set_style_text_color(j, tone, 0);
        lv_obj_align(j, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 4);
    }

    auto* rule = lv_obj_create(content_);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
    lv_obj_set_style_bg_color(rule, p.border, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 19);

    // A filter that matches nothing: say so where the list would be, so an
    // empty page never reads as "no payloads stored".
    if (count == 0) {
        auto* nomatch = lv_label_create(content_);
        const std::string msg = "No payload matches \"" + g_filter + "\".";
        lv_label_set_text(nomatch, msg.c_str());
        lv_obj_set_style_text_font(nomatch, face(f_value), 0);
        lv_obj_set_style_text_color(nomatch, p.text_secondary, 0);
        lv_obj_set_width(nomatch, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(nomatch, LV_LABEL_LONG_DOT);
        lv_obj_align(nomatch, LV_ALIGN_TOP_LEFT, metric::kGutter, kListTop);
        return;
    }

    // --- the list, scrolled to keep the cursor in view ---------------------
    const int visible = list_rows_that_fit(state != 0);
    const int first = list_first_row(cursor, count, visible);

    // The selected payload's category, read once (cached), shown as a dim tag
    // on the cursor row -- so scrolling says what kind each payload is without
    // reading every file on the device.
    const service::PayloadSummary& sel = ensure_summary(cursor);
    const bool show_cat = sel.ok && !sel.category.empty() && sel.category != "Uncategorised";

    for (int row = 0; row < visible && first + row < count; ++row) {
        const int index = first + row;
        const int pidx = g_view[static_cast<std::size_t>(index)];
        const bool here = index == cursor;
        const int y = kListTop + row * kListPitch;

        if (here) {
            make_selection_band(content_, metric::kGutter - 3, y,
                                kScreenWidth - (metric::kGutter * 2) + 6,
                                face(f_value), p.brass);
        }

        if (here && show_cat) {
            auto* cat = lv_label_create(content_);
            lv_label_set_text(cat, sel.category.c_str());
            lv_obj_set_style_text_font(cat, view::board::type(assets()).caps, 0);
            lv_obj_set_style_text_color(cat, p.brass, 0);
            lv_obj_set_style_translate_y(cat, 2, 0);
            lv_obj_align(cat, LV_ALIGN_TOP_RIGHT, -metric::kGutter, y);
        }

        auto* name = lv_label_create(content_);
        lv_obj_set_style_translate_y(name, 1, 0);
        lv_label_set_text(name, service::display_name(g_payloads[static_cast<std::size_t>(pidx)], pidx).c_str());
        // File names are quoted exactly, so they are set in the mono.
        lv_obj_set_style_text_font(name, view::board::type(assets()).mono, 0);
        lv_obj_set_style_text_color(name, here ? p.text : p.text_secondary, 0);
        lv_obj_set_width(name, kScreenWidth - (metric::kGutter * 2) - (here && show_cat ? 76 : 10));
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
    }

    // --- the band: confirm, or what just happened --------------------------
    if (state == 0) {
        return;
    }

    std::string danger_line;  // storage for a built message; must outlive the label set
    const char* message = nullptr;
    lv_color_t tone = p.text_disabled;
    switch (state) {
        case 1:
            // Named, not implied: this types into whatever is plugged in --
            // and when nothing is, say so before the operator commits.
            if (link == service::UsbLink::Connected) {
                // What it does outranks the generic prompt: if the Inspector
                // flagged something, name it here, at the moment of firing.
                const service::PayloadSummary& sum = ensure_summary(cursor);
                if (!sum.dangers.empty()) {
                    const service::DangerFlag& d = top_danger(sum);
                    danger_line = std::string(d.plain) + " - run it?";
                    message = danger_line.c_str();
                    tone = severe(d.kind) ? p.error : p.warning;
                }
                else {
                    message = "Run it? It types into the connected computer.";
                    tone = p.brass;
                }
            }
            else {
                switch (link) {
                    case service::UsbLink::HostMode:
                        message = "USB-SW is on HUB: nothing will receive it. Run anyway?";
                        break;
                    case service::UsbLink::Silent:
                        message = "Computer unplugged or asleep. Run anyway?";
                        break;
                    case service::UsbLink::Unconfirmed:
                        message = "Can't confirm a computer is there. Run anyway?";
                        break;
                    default:
                        message = "No computer connected. Run anyway?";
                        break;
                }
                tone = p.warning;
            }
            break;
        case 2: message = "Starting..."; tone = p.text_secondary; break;
        case 3: message = g_message.c_str(); tone = g_message_is_warning ? p.warning : p.success; break;
        case 4:
        default: message = g_message.empty() ? "It would not run." : g_message.c_str();
                 tone = p.error;
                 break;
    }

    auto* band = view::board::band(content_, p, false);

    auto* text = lv_label_create(band);
    lv_label_set_text(text, message);
    lv_obj_set_style_text_font(text, face(f_note), 0);
    lv_obj_set_style_text_color(text, tone, 0);
    lv_obj_set_width(text, kScreenWidth - (metric::kGutter * 2));
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    // An explicit single-line height is what makes LONG_DOT actually clip.
    // Without it the label is content-sized, a long message wraps to a second
    // line, and that line prints straight through the key hints below -- which
    // is how "Apply airgap? ..." came out overlapping "Y yes  N cancel".
    lv_obj_set_height(text, band_line_height(face(f_note)));
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

    if (state == 3 && g_message_is_warning) {
        auto* advice = lv_label_create(band);
        lv_label_set_text(advice, service::usb_link_advice(link));
        lv_obj_set_style_text_font(advice, face(f_note), 0);
        lv_obj_set_style_text_color(advice, p.text_secondary, 0);
        lv_obj_set_width(advice, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(advice, LV_LABEL_LONG_DOT);
        lv_obj_set_height(advice, band_line_height(face(f_note)));
        lv_obj_align(advice, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 1));
    }

    if (state == 1) {
        view::board::key_hints(band, "Y run    N cancel", view::board::type(assets()), p, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
