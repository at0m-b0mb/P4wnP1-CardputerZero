/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Reading a stored HID payload WITHOUT running it: Payload Studio's Inspector.
 *
 * Pure: a script's text in, a summary out. No sockets, no filesystem and no
 * LVGL, so every shape can be pinned on a host (tests/test_hidscript.cpp). The
 * screen reads the .js off disk (the engine has no RPC for a stored script's
 * source -- only a running job's) and hands the text here.
 *
 * P4wnP1 payloads are HIDScript: JavaScript run by the engine, with type(),
 * press(), delay(), layout() and typingSpeed() among the calls. Because it is a
 * real language, a value built at runtime -- type(buildCmd()) -- cannot be read
 * statically. This reader is therefore BEST-EFFORT and says so: what it could
 * not resolve is counted in `unresolved_lines` rather than guessed at. Honesty
 * about the unknown is the same rule the rest of the panel follows, and here it
 * is the whole point: a summary that quietly dropped the dynamic half of a
 * script would be worse than none.
 */

#pragma once

#include <string>
#include <vector>

namespace service {

// A line that does something an operator should see before firing. Named in
// plain words; NEVER a reason to block -- the panel names the risk and leaves
// the decision to the person, exactly as the deploy confirm does.
struct DangerFlag {
    enum class Kind {
        DownloadExec,   // fetches code and runs it
        EncodedExec,    // runs base64/encoded code
        AvTamper,       // weakens antivirus or firewall
        Persistence,    // installs itself to run again later
        CredAccess,     // reads stored credentials
        Destructive,    // deletes or wipes files
    };
    Kind kind;
    std::string plain;  // plain-words description, ready for the screen
    int line;           // 1-based line it was seen on
};

// What the Inspector knows about a payload. Every field is best-effort and may
// be empty/zero; `unresolved_lines` says how much could not be read, so the
// screen can show "and 3 lines I could not analyse" rather than imply the
// summary is complete.
struct PayloadSummary {
    bool ok = false;               // false: nothing to summarise (empty/blank source)
    std::string title;             // @title, else first comment, else first line of code
    std::string category;          // @category, else empty (screen shows "Uncategorised")
    std::string description;       // @desc / @description, else empty
    std::string target_os;         // "Windows" | "macOS" | "Linux" | "" (unknown)
    std::string layout;            // from layout("..") e.g. "us"; "" if unset
    int keystrokes = 0;            // typed characters + key-press chords it could count
    int est_runtime_ms = 0;        // Σ delay + typed chars x per-char + presses (an estimate)
    int unresolved_lines = 0;      // lines with a dynamic arg or a loop: counts are not exact
    std::vector<DangerFlag> dangers;
};

// Read a payload's HIDScript source into a summary. Pure and bounded: a
// pathological script cannot make it do unbounded work (counts and the danger
// list are capped, the same discipline as catalog.h).
PayloadSummary summarize(const std::string& source);

// A short label for a danger kind, for the screen and for tests.
const char* danger_kind_name(DangerFlag::Kind kind);

// One played action on the Rehearsal timeline: a payload replayed on screen,
// keystroke by keystroke, with nothing attached. summarize() aggregates the
// same calls into totals; this keeps them as an ORDERED list, in the order they
// appear in the source (left to right within a line), so the screen can step
// through them. Durations are the same best-effort estimates summarize() uses
// (true-time, not a promise); the screen decides how fast to actually play.
struct RehearsalStep {
    enum class Kind {
        Type,    // types a string literal      -- text is the literal body
        Press,   // presses a key chord          -- text is the chord, e.g. "GUI r"
        Delay,   // waits                         -- dur_ms is the wait
        Layout,  // sets the keyboard layout      -- text is e.g. "us"
    };
    Kind kind;
    std::string text;       // see Kind; empty for Delay and for an unresolved step
    bool resolved = true;   // false: type(variable) / delay(expr) -- an honest unknown
    int at_ms = 0;          // cumulative start time on the timeline (estimate)
    int dur_ms = 0;         // this step's own duration (estimate; 0 when unresolved)
    int line = 0;           // 1-based source line
};

// Walk a payload's HIDScript source into an ordered timeline. Pure and bounded
// (the step count is capped, like summarize()'s totals), reusing the same
// best-effort reader: a value built at runtime -- type(buildCmd()) -- becomes a
// step with resolved == false rather than a guess. A comment-only or blank
// source yields no steps.
std::vector<RehearsalStep> rehearse(const std::string& source);

// A short label for a step kind, for the screen and for tests.
const char* rehearsal_kind_name(RehearsalStep::Kind kind);

} // namespace service
