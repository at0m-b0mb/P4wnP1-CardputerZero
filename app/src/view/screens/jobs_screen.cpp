/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "jobs_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "freshness.h"
#include "redact.h"
#include "input_activity.h"
#include "rpc_client.h"
#include "token_source.h"
#include "board.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <string>
#include <vector>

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

std::int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Row {
    int id = 0;
    std::string label;
};

// Survives screen rebuilds, so paging away and back does not blank the list.
std::vector<Row> g_rows;

// Set once this page has rows worth drawing without a fetch.
bool g_loaded = false;

// A job's label is read from its source comment and never changes while that
// job exists, but poll() used to re-read one per visible row EVERY two
// seconds: five blocking calls on the UI thread, on top of the three the poll
// already makes. Keys are read inside lv_timer_handler(), the same call these
// run in, so each one is time the device ignores the keyboard -- which is the
// lag the panel had and the web console did not.
//
// Keyed by job id, and an id is dropped as soon as it leaves the running
// list. The engine can restart and hand the same id to a different job, but
// only after the old one is gone, so the entry is always evicted first.
std::map<int, std::string> g_label_cache;

std::string label_for(service::RpcClient& client, int id) {
    const auto found = g_label_cache.find(id);
    if (found != g_label_cache.end()) {
        return found->second;
    }
    std::string label = client.job_label(id);
    g_label_cache.emplace(id, label);
    return label;
}

void forget_labels_except(const std::vector<int>& live) {
    for (auto it = g_label_cache.begin(); it != g_label_cache.end();) {
        it = (std::find(live.begin(), live.end(), it->first) == live.end())
                 ? g_label_cache.erase(it)
                 : std::next(it);
    }
}
bool g_ever_reached = false;
bool g_last_attempt_ok = false;
int g_misses = 0;  // unanswered polls in a row (service::record_attempt)
constexpr int kJobsTimeoutMs = 1200;
std::int64_t g_last_ok_ms = 0;
std::string g_message;

// Trigger-action set state, refreshed on each poll.
service::RpcClient::DeployedTAS g_deployed_tas;
std::vector<std::string> g_stored_tas;
JobsAction g_jobs_action = JobsAction::StopAll;
// The trigger-action set the band is asking about, by NAME, captured when it
// was armed. Confirming by cursor index meant a list re-read in between (the
// 2 s poll, or a set added in the web console) could apply or delete a
// different set from the one the operator said yes to.
std::string g_armed_tas;

bool cursor_on_a_set(int32_t cursor) {
    return cursor >= 0 && cursor < static_cast<int32_t>(g_stored_tas.size());
}

// After the list changes: keep the cursor on a row that exists.
void clamp_tas_cursor(viewmodel::BaseViewModel& view_model) {
    const int32_t count = static_cast<int32_t>(g_stored_tas.size());
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor >= count || cursor < 0) {
        view_model.set_gadget_cursor(count > 0 ? count - 1 : 0);
    }
}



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

int job_count() {
    return static_cast<int>(g_rows.size());
}

int stored_tas_count() {
    return static_cast<int>(g_stored_tas.size());
}

JobsAction jobs_action() { return g_jobs_action; }

void arm_deploy_tas(viewmodel::BaseViewModel& view_model) {
    if (g_stored_tas.empty() || view_model.deploy_state() != 0) return;
    const int32_t cursor = view_model.gadget_cursor();
    if (!cursor_on_a_set(cursor)) return;
    g_armed_tas = g_stored_tas[static_cast<std::size_t>(cursor)];
    g_jobs_action = JobsAction::DeployTAS;
    view_model.set_deploy_state(1);
}

void arm_delete_tas(viewmodel::BaseViewModel& view_model) {
    if (g_stored_tas.empty() || view_model.deploy_state() != 0) return;
    const int32_t cursor = view_model.gadget_cursor();
    if (!cursor_on_a_set(cursor)) return;
    g_armed_tas = g_stored_tas[static_cast<std::size_t>(cursor)];
    g_jobs_action = JobsAction::DeleteTAS;
    view_model.set_deploy_state(1);
}

void confirm_deploy_tas(viewmodel::BaseViewModel& view_model) {
    if (g_armed_tas.empty() || !g_rows.empty()) {
        // A job started after the band went up: the band is gone from the
        // screen, so the question it asked is not answered by this Y.
        g_message = g_armed_tas.empty() ? "Nothing selected." : "A job started. Nothing applied.";
        g_jobs_action = JobsAction::StopAll;
        g_armed_tas.clear();
        view_model.set_deploy_state(4);
        return;
    }
    const std::string name = g_armed_tas;
    g_armed_tas.clear();
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(4000);
    const service::ActionOutcome out = client.deploy_stored_trigger_action_sets(name);
    g_message = out.ok ? "Applied trigger set: " + name : out.error;
    g_jobs_action = JobsAction::StopAll;
    view_model.set_deploy_state(out.ok ? 3 : 4);
}

void confirm_delete_tas(viewmodel::BaseViewModel& view_model) {
    if (g_armed_tas.empty() || !g_rows.empty()) {
        g_message = g_armed_tas.empty() ? "Nothing selected." : "A job started. Nothing deleted.";
        g_jobs_action = JobsAction::StopAll;
        g_armed_tas.clear();
        view_model.set_deploy_state(4);
        return;
    }
    const std::string name = g_armed_tas;
    g_armed_tas.clear();
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(4000);
    const service::ActionOutcome out = client.delete_stored_trigger_action_sets(name);
    g_message = out.ok ? "Deleted: " + name : out.error;
    g_jobs_action = JobsAction::StopAll;
    if (out.ok) {
        g_stored_tas.erase(std::remove(g_stored_tas.begin(), g_stored_tas.end(), name),
                           g_stored_tas.end());
        clamp_tas_cursor(view_model);
    }
    view_model.set_deploy_state(out.ok ? 3 : 4);
}

void cancel_all_jobs(viewmodel::BaseViewModel& view_model) {
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(4000);
    const bool stopped = client.cancel_all_jobs();
    g_message = stopped ? "Stopped. Nothing is typing now."
                        : "Could not stop the running jobs.";
    view_model.set_deploy_state(stopped ? 3 : 4);
}

JobsScreen::JobsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

JobsScreen::~JobsScreen() {
    // The timer holds a this pointer. Left alive it fires against a destroyed
    // screen the next time the page changes.
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
}

void JobsScreen::poll_timer_cb(lv_timer_t* timer) {
    // Not while the operator is still pressing: this call blocks the
    // thread that reads the keyboard (service/input_activity.h). The
    // timer keeps its period and comes round again.
    if (service::keys_recently_active()) {
        return;
    }
    auto* self = static_cast<JobsScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void JobsScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<JobsScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void JobsScreen::poll() {
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(service::poll_timeout_ms(g_misses, kJobsTimeoutMs));

    const service::JobIds ids = client.running_job_ids();
    // One miss is not "Lost": it is confirmed by a quick second poll first
    // (service/freshness.h, "one slow answer is not a lost service").
    g_last_attempt_ok = service::record_attempt(ids.ok, g_misses);
    if (poll_timer_) {
        lv_timer_set_period(poll_timer_, service::next_poll_ms(g_misses, kJobsPollMs));
        if (service::confirming(g_misses)) {
            lv_timer_reset(poll_timer_);
        }
    }

    if (ids.ok) {
        forget_labels_except(ids.ids);
        std::vector<Row> rows;
        rows.reserve(ids.ids.size());
        for (std::size_t i = 0; i < ids.ids.size(); ++i) {
            Row row;
            row.id = ids.ids[i];
            if (i < static_cast<std::size_t>(view::list_rows_that_fit(false))) {
                row.label = label_for(client, row.id);
            }
            rows.push_back(row);
        }
        g_rows = std::move(rows);
        g_ever_reached = true;
        g_last_ok_ms = now_ms();

        // The trigger-set list is NOT re-read while a band is up, as on the
        // Network and Bluetooth pages: the operator is answering a question
        // about the list they can see.
        if (view_model().deploy_state() == 0) {
            g_deployed_tas = client.fetch_deployed_trigger_action_set();
            const service::Listing tas_list = client.list_stored_trigger_action_sets();
            if (tas_list.ok) {
                g_stored_tas = tas_list.items;
                clamp_tas_cursor(view_model());
            }
        }
        else if (view_model().deploy_state() == 1 && !g_rows.empty() &&
                 (g_jobs_action == JobsAction::DeployTAS ||
                  g_jobs_action == JobsAction::DeleteTAS)) {
            // A job started while "Apply X?" was up. The job list takes the
            // screen and the band with it, so withdraw the question rather
            // than leave an invisible one for a later Y to answer.
            g_jobs_action = JobsAction::StopAll;
            g_armed_tas.clear();
            view_model().set_deploy_state(0);
            return;  // the state change re-renders
        }
    }

    render();
}

void JobsScreen::build_content(lv_obj_t* content) {
    content_ = content;

    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    // Entering a page must not block on the engine. Tab rebuilds the screen,
    // and this poll used to run while the key was still being handled. Once
    // this page has data, draw it and let the timer refresh when keys settle.
    if (!service::skip_entry_fetch(g_loaded)) {
        poll();
        g_loaded = true;
    }
    poll_timer_ = lv_timer_create(poll_timer_cb, service::next_poll_ms(g_misses, kJobsPollMs), this);
}

void JobsScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const int32_t state = view_model().deploy_state();
    const service::Freshness fresh = service::assess(
        g_ever_reached, g_last_ok_ms, g_last_attempt_ok, now_ms(), kJobsStaleMs);

    auto* f_head  = assets().load_standard_font(metric::kTextTitle, app::StandardFontWeight::Bold);
    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    // --- never got an answer ----------------------------------------------
    if (fresh.state == service::Liveness::NeverReached) {
        auto* none = lv_label_create(content_);
        lv_label_set_text(none, "No service");
        lv_obj_set_style_text_font(none, face(f_head), 0);
        lv_obj_set_style_text_color(none, p.error, 0);
        lv_obj_align(none, LV_ALIGN_TOP_LEFT, metric::kGutter, 6);

        auto* why = lv_label_create(content_);
        lv_label_set_text(why, "Whether anything is running cannot be known from here.");
        lv_obj_set_style_text_font(why, face(f_note), 0);
        lv_obj_set_style_text_color(why, p.text_disabled, 0);
        lv_obj_set_width(why, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(why, LV_LABEL_LONG_WRAP);
        lv_obj_align(why, LV_ALIGN_TOP_LEFT, metric::kGutter, 27);
        return;
    }

    const bool live = fresh.state == service::Liveness::Live;

    // --- header ------------------------------------------------------------
    char head[48];
    if (g_rows.empty()) {
        std::snprintf(head, sizeof(head), "Nothing running");
    }
    else {
        std::snprintf(head, sizeof(head), "%d running", static_cast<int>(g_rows.size()));
    }
    const board::Type t = board::type(assets());
    {
        auto* caption = board::caption(content_, head, t, p, metric::kGutter, 4);
        if (g_rows.empty() || !live) {
            lv_obj_set_style_text_color(caption, g_rows.empty() ? p.text_secondary
                                                                : p.text_disabled, 0);
        }
    }

    {
        // The age matters more here than anywhere: this is the screen you
        // read to decide whether a payload has finished.
        char stamp[40];
        if (live) {
            std::snprintf(stamp, sizeof(stamp), "live");
        }
        else {
            char age[24];
            age_text(age, sizeof(age), fresh.age_ms);
            std::snprintf(stamp, sizeof(stamp), "%s, last read %s",
                          service::headline(fresh.state), age);
        }
        auto* s = lv_label_create(content_);
        lv_label_set_text(s, stamp);
        lv_obj_set_style_text_font(s, face(f_note), 0);
        lv_obj_set_style_text_color(
            s, live ? p.success
                    : (fresh.state == service::Liveness::Lost ? p.error : p.warning), 0);
        lv_obj_align(s, LV_ALIGN_TOP_RIGHT, -metric::kGutter, 2);
    }

    auto* rule = lv_obj_create(content_);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, kScreenWidth - (metric::kGutter * 2), metric::kHairline);
    lv_obj_set_style_bg_color(rule, p.border, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, 19);

    // --- nothing running: show stored TAS sets as a navigable list ----------
    if (g_rows.empty()) {
        const int32_t cursor = view_model().gadget_cursor();

        if (g_stored_tas.empty()) {
            auto* quiet = lv_label_create(content_);
            lv_label_set_text(quiet, live
                                         ? "No payload is typing into the attached host."
                                         : "Nothing was running when this was last read.");
            lv_obj_set_style_text_font(quiet, face(f_note), 0);
            lv_obj_set_style_text_color(quiet, p.text_disabled, 0);
            lv_obj_set_width(quiet, kScreenWidth - (metric::kGutter * 2));
            lv_label_set_long_mode(quiet, LV_LABEL_LONG_WRAP);
            lv_obj_align(quiet, LV_ALIGN_TOP_LEFT, metric::kGutter, 26);
            return;
        }

        // Active TAS summary at top
        if (g_deployed_tas.ok && !g_deployed_tas.name.empty()) {
            char detail[64];
            std::snprintf(detail, sizeof(detail), "active: %s (%d/%d)",
                          g_deployed_tas.name.c_str(),
                          g_deployed_tas.active_count, g_deployed_tas.trigger_count);
            auto* td = lv_label_create(content_);
            lv_label_set_text(td, detail);
            lv_obj_set_style_text_font(td, face(f_note), 0);
            lv_obj_set_style_text_color(td, p.text_disabled, 0);
            lv_obj_set_width(td, kScreenWidth - (metric::kGutter * 2));
            lv_label_set_long_mode(td, LV_LABEL_LONG_DOT);
            lv_obj_align(td, LV_ALIGN_TOP_LEFT, metric::kGutter, kListTop - 2);
        }

        // Stored TAS list
        constexpr int kTASListTop = 36;
        constexpr int kTASPitch = 14;
        const int tas_count = static_cast<int>(g_stored_tas.size());
        const int visible = list_rows_that_fit(state != 0);
        const int first = list_first_row(cursor, tas_count, visible);

        for (int row = 0; row < visible && first + row < tas_count; ++row) {
            const int index = first + row;
            const bool here = index == cursor;
            const int y = kTASListTop + row * kTASPitch;
            const bool is_active = g_deployed_tas.ok &&
                                   g_stored_tas[static_cast<std::size_t>(index)] == g_deployed_tas.name;

            if (here) {
                make_selection_band(content_, metric::kGutter - 3, y,
                                    kScreenWidth - (metric::kGutter * 2) + 6,
                                    face(f_value), p.brass);
            }

            auto* name = lv_label_create(content_);
            lv_label_set_text(name, g_stored_tas[static_cast<std::size_t>(index)].c_str());
            lv_obj_set_style_text_font(name, here ? face(f_value) : face(f_label), 0);
            lv_obj_set_style_text_color(name, here ? p.text : p.text_secondary, 0);
            lv_obj_set_width(name, kScreenWidth - (metric::kGutter * 2) - 50);
            lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter, y);

            if (is_active) {
                constexpr int kPipSz = 4;
                const int pip_vy = (lv_font_get_line_height(face(f_note)) - kPipSz) / 2;
                const int tag_x = kScreenWidth - metric::kGutter - 40;

                auto* dot = lv_obj_create(content_);
                lv_obj_remove_style_all(dot);
                lv_obj_set_size(dot, kPipSz, kPipSz);
                lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_style_bg_color(dot, p.success, 0);
                lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
                lv_obj_align(dot, LV_ALIGN_TOP_LEFT, tag_x, y + 1 + pip_vy);

                auto* tag = lv_label_create(content_);
                lv_label_set_text(tag, "active");
                lv_obj_set_style_text_font(tag, face(f_note), 0);
                lv_obj_set_style_text_color(tag, p.success, 0);
                lv_obj_align(tag, LV_ALIGN_TOP_LEFT, tag_x + kPipSz + 3, y + 1);
            }
        }

        // --- band for TAS actions ---------------------------------------------
        if (state == 0) {
            return;
        }

        const char* message = nullptr;
        lv_color_t tone = p.text_disabled;
        std::string tas_prompt;
        switch (state) {
            case 1:
                // The armed name, not the row under the cursor: the band
                // asks about exactly what Y will act on.
                if (g_jobs_action == JobsAction::DeployTAS) {
                    tas_prompt = "Apply \"" + g_armed_tas + "\"?";
                    message = tas_prompt.c_str();
                    tone = p.brass;
                } else if (g_jobs_action == JobsAction::DeleteTAS) {
                    tas_prompt = "Delete \"" + g_armed_tas + "\"?";
                    message = tas_prompt.c_str();
                    tone = p.warning;
                }
                break;
            case 2: message = "Working..."; tone = p.text_secondary; break;
            case 3: message = g_message.c_str(); tone = p.success; break;
            case 4:
            default:
                message = g_message.empty() ? "Refused." : g_message.c_str();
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
        lv_obj_set_height(text, band_line_height(face(f_note)));
        lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

        if (state == 1) {
            view::board::key_hints(band, g_jobs_action == JobsAction::DeleteTAS
                                        ? "Y delete    N cancel"
                                        : "Y apply    N cancel", view::board::type(assets()), p, metric::kGutter, band_line_y(face(f_note), 1));
        }
        return;
    }

    // --- the rows ----------------------------------------------------------
    const lv_color_t id_colour = live ? p.text : p.text_disabled;
    const int count = static_cast<int>(g_rows.size());

    // The band here is 24 px, not the list pages' 34: it carries one line.
    constexpr int kJobBand = 24;
    int visible = (kContentHeight - kListTop - (state != 0 ? kJobBand : 0)) / kListPitch;
    if (count > visible) {
        --visible;  // the last line says how many more there are
    }
    for (int row = 0; row < visible && row < count; ++row) {
        const Row& job = g_rows[static_cast<std::size_t>(row)];
        const int y = kListTop + row * kListPitch;

        char id_text[16];
        std::snprintf(id_text, sizeof(id_text), "job %d", job.id);
        auto* id_label = lv_label_create(content_);
        lv_label_set_text(id_label, id_text);
        lv_obj_set_style_text_font(id_label, face(f_value), 0);
        lv_obj_set_style_text_color(id_label, id_colour, 0);
        lv_obj_align(id_label, LV_ALIGN_TOP_LEFT, metric::kGutter + 12, y);
        // A running job is a piece in play: solid green while the reading is
        // live, an empty square when it is only last-known.
        board::piece(content_, metric::kGutter, y + (lv_font_get_line_height(t.text) - 7) / 2, 7,
                     live ? board::Piece::Live : board::Piece::Off, p);

        // No invented name. Where the source gave nothing usable the row
        // stays the id alone and says so, rather than showing a filename the
        // service never told us.
        auto* name = lv_label_create(content_);
        const std::string shown = service::display_name(job.label, row);
        lv_label_set_text(name, job.label.empty() ? "source has no title" : shown.c_str());
        lv_obj_set_style_text_font(name, face(f_label), 0);
        lv_obj_set_style_text_color(name, job.label.empty() ? p.text_disabled
                                                            : p.text_secondary, 0);
        lv_obj_set_width(name, kScreenWidth - (metric::kGutter * 2) - 68);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter + 64, y);
    }

    if (count > visible) {
        char more[32];
        std::snprintf(more, sizeof(more), "+%d more", count - visible);
        auto* m = lv_label_create(content_);
        lv_label_set_text(m, more);
        lv_obj_set_style_text_font(m, face(f_note), 0);
        lv_obj_set_style_text_color(m, p.text_disabled, 0);
        lv_obj_align(m, LV_ALIGN_TOP_LEFT, metric::kGutter, kListTop + visible * kListPitch);
    }

    // --- the band ----------------------------------------------------------
    if (state == 0) {
        return;
    }

    const char* message = nullptr;
    lv_color_t tone = p.text_disabled;
    switch (state) {
        case 2: message = "Stopping..."; tone = p.text_secondary; break;
        case 3: message = g_message.c_str(); tone = p.success; break;
        case 4:
        default:
            message = g_message.empty() ? "It would not stop." : g_message.c_str();
            tone = p.error;
            break;
    }

    auto* band = board::band(content_, p, false);
    lv_obj_set_height(band, kJobBand);

    auto* text = lv_label_create(band);
    lv_label_set_text(text, message);
    lv_obj_set_style_text_font(text, face(f_note), 0);
    lv_obj_set_style_text_color(text, tone, 0);
    lv_obj_set_width(text, kScreenWidth - (metric::kGutter * 2));
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, 5);
}

} // namespace screen
