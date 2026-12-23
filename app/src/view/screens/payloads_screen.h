/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "base_screen.h"

namespace screen {

// How many payload rows fit the content area at once.

// Run the payload under the cursor. Blocking only for the start: the service
// returns as soon as the job is launched, never when the script finishes.
void run_selected_payload(viewmodel::BaseViewModel& view_model);

// Stop everything that is running.
void cancel_all_payloads(viewmodel::BaseViewModel& view_model);

// How many payloads are shown right now, so the key handler knows how far the
// cursor may travel. This is the FILTERED count: with a filter active it is the
// number of matches, not the number stored.
int payload_count();

// The library filter: type a fragment of a name to narrow the list. Open vs
// closed is a mode of the Payloads page -- while it is open the keyboard is in
// text entry and every printable key edits the query; closed, the query stays
// applied until cleared. app.cpp drives platform::set_text_entry() to match
// payload_filter_open(); the screen owns the query and the filtered view.
bool payload_filter_open();
void open_payload_filter(viewmodel::BaseViewModel& view_model);
void close_payload_filter(viewmodel::BaseViewModel& view_model, bool keep_query);
void payload_filter_append(char c, viewmodel::BaseViewModel& view_model);
void payload_filter_backspace(viewmodel::BaseViewModel& view_model);

// The Rehearsal: play the selected payload on screen, keystroke by keystroke,
// with nothing attached (deploy_state 6). Opened from the list or the Inspector
// with R; while it is the state, app.cpp routes Space (play/pause), Left/Right
// (step) and Esc (back) to these. A screen timer advances playback on its own.
void open_rehearsal(viewmodel::BaseViewModel& view_model);
void close_rehearsal(viewmodel::BaseViewModel& view_model);
void rehearsal_toggle_play(viewmodel::BaseViewModel& view_model);
void rehearsal_step(viewmodel::BaseViewModel& view_model, int delta);

class PayloadsScreen : public BaseScreen {
public:
    PayloadsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~PayloadsScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();

    static void state_changed(lv_observer_t* observer, lv_subject_t* subject);
    // The header and the "Run it?" band both say whether a computer is
    // listening; this re-reads the link every 250 ms and redraws only when it
    // changed, so they cannot keep a state the cable has already left.
    static void link_timer_cb(lv_timer_t* timer);
    // Advances the Rehearsal while it plays: the one screen timer that moves
    // state on its own, rather than redrawing an unchanged page.
    static void rehearsal_timer_cb(lv_timer_t* timer);

    lv_obj_t* content_{nullptr};
    lv_timer_t* link_timer_{nullptr};
    lv_timer_t* rehearsal_timer_{nullptr};
    int shown_link_{-1};
};

} // namespace screen
