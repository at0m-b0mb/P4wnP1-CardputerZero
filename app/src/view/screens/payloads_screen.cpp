/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "payloads_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "redact.h"
#include "rpc_client.h"
#include "token_source.h"
#include "usb_link.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <cstdlib>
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

// Listed once per screen build rather than per render: a render happens on
// every cursor move and the list does not change under the operator's thumb.
std::vector<std::string> g_payloads;
std::string g_message;
bool g_message_is_warning = false;
int g_running_jobs = 0;
int g_bash_script_count = 0;

} // namespace

int payload_count() {
    return static_cast<int>(g_payloads.size());
}

void run_selected_payload(viewmodel::BaseViewModel& view_model) {
    const int32_t cursor = view_model.gadget_cursor();
    if (cursor < 0 || cursor >= static_cast<int32_t>(g_payloads.size())) {
        g_message = "Nothing selected.";
        view_model.set_deploy_state(4);
        return;
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(6000);  // covers the start, never the script
    const service::RunOutcome out = client.run_payload(g_payloads[static_cast<std::size_t>(cursor)]);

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
    service::RpcClient client(api_base(), token_path());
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
}

void PayloadsScreen::link_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<PayloadsScreen*>(lv_timer_get_user_data(timer));
    if (self && static_cast<int>(service::read_usb_link()) != self->shown_link_) {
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

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1500);
    g_payloads = client.list_payloads();
    const service::StatusSnapshot s = client.fetch_status();
    g_running_jobs = s.jobs_running;
    const service::Listing bash = client.list_bash_scripts();
    g_bash_script_count = bash.ok ? static_cast<int>(bash.items.size()) : 0;

    // Reuse the Cable screen's cursor: only one list is ever on screen, and a
    // second cursor subject would be a second thing to keep in step.
    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    render();
    link_timer_ = lv_timer_create(link_timer_cb, service::kUsbLinkPollMs, this);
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

    // --- header: how many, and what is already running ---------------------
    const int count = static_cast<int>(g_payloads.size());
    char head[48];
    std::snprintf(head, sizeof(head), "Payload %d of %d", cursor + 1, count);
    auto* caption = lv_label_create(content_);
    lv_label_set_text(caption, head);
    lv_obj_set_style_text_font(caption, face(f_label), 0);
    lv_obj_set_style_text_color(caption, p.text_secondary, 0);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, metric::kGutter, 1);

    // Top right: whether anything can receive a payload, then what is
    // already running. A missing computer outranks a running count, because
    // a running job with no computer is the thing the operator cannot see.
    {
        char right[40] = "";
        lv_color_t tone = p.brass;
        if (link != service::UsbLink::Connected) {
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

    // --- the list, scrolled to keep the cursor in view ---------------------
    const int visible = list_rows_that_fit(state != 0);
    const int first = list_first_row(cursor, count, visible);

    for (int row = 0; row < visible && first + row < count; ++row) {
        const int index = first + row;
        const bool here = index == cursor;
        const int y = kListTop + row * kListPitch;

        if (here) {
            make_selection_band(content_, metric::kGutter - 3, y,
                                kScreenWidth - (metric::kGutter * 2) + 6,
                                face(f_value), p.brass);
        }

        auto* name = lv_label_create(content_);
        lv_label_set_text(name, service::display_name(g_payloads[static_cast<std::size_t>(index)], index).c_str());
        lv_obj_set_style_text_font(name, here ? face(f_value) : face(f_label), 0);
        lv_obj_set_style_text_color(name, here ? p.text : p.text_secondary, 0);
        lv_obj_set_width(name, kScreenWidth - (metric::kGutter * 2) - 10);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, metric::kGutter, y);
    }

    // --- the band: confirm, or what just happened --------------------------
    if (state == 0) {
        return;
    }

    const char* message = nullptr;
    lv_color_t tone = p.text_disabled;
    switch (state) {
        case 1:
            // Named, not implied: this types into whatever is plugged in --
            // and when nothing is, say so before the operator commits.
            if (link == service::UsbLink::Connected) {
                message = "Run it? It types into the connected computer.";
                tone = p.brass;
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

    auto* band = lv_obj_create(content_);
    lv_obj_remove_style_all(band);
    lv_obj_set_size(band, kScreenWidth, kBandHeight);
    lv_obj_set_style_bg_color(band, p.surface, 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(band, p.border, 0);
    lv_obj_set_style_border_width(band, metric::kHairline, 0);
    lv_obj_set_style_border_side(band, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_pad_all(band, 0, 0);
    lv_obj_clear_flag(band, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(band, LV_ALIGN_BOTTOM_MID, 0, 0);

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
        auto* keys = lv_label_create(band);
        lv_label_set_text(keys, "Y run    N cancel");
        lv_obj_set_style_text_font(keys, face(f_note), 0);
        lv_obj_set_style_text_color(keys, p.text_secondary, 0);
        lv_obj_align(keys, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
