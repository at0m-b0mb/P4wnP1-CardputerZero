/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "hidscript.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace service {
namespace {

// Estimates, not device truth. typingSpeed() overrides the per-character cost
// when a payload sets it; a press chord is charged a flat cost. The screen
// shows "~N s", never a promise.
constexpr int kDefaultPerCharMs = 15;
constexpr int kPressMs = 10;

// A reply, or a payload, cannot make the reader do unbounded work -- the same
// rule catalog.h follows for a stored-item list.
constexpr int kMaxKeystrokes = 100000;
constexpr int kMaxRuntimeMs = 24 * 3600 * 1000;  // a day; nothing plausibly longer
constexpr std::size_t kMaxDangers = 64;
constexpr std::size_t kMaxCallsPerLine = 64;

std::string to_lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string trim(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

// Typed characters in a string literal's body: an escape (\n, \", ...) is one
// character, and a UTF-8 continuation byte is not a new one, so "e-acute" in
// two bytes counts once.
int count_typed_chars(const std::string& body) {
    int n = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(body[i]);
        if (c == '\\' && i + 1 < body.size()) {
            ++n;
            ++i;
            continue;
        }
        if ((c & 0xC0) == 0x80) {
            continue;  // UTF-8 continuation byte
        }
        ++n;
    }
    return n;
}

// Call sites of `name(` on a lowered line, returning the index just past each
// '('. Needs a word boundary before the name, so "type(" is found but
// "prototype(" is not, and allows spaces before the paren.
std::vector<std::size_t> find_calls(const std::string& low, const std::string& name) {
    std::vector<std::size_t> out;
    std::size_t pos = 0;
    while (out.size() < kMaxCallsPerLine) {
        pos = low.find(name, pos);
        if (pos == std::string::npos) {
            break;
        }
        const std::size_t after = pos + name.size();
        const bool left_boundary =
            pos == 0 ||
            !(std::isalnum(static_cast<unsigned char>(low[pos - 1])) || low[pos - 1] == '_');
        std::size_t j = after;
        while (j < low.size() && (low[j] == ' ' || low[j] == '\t')) {
            ++j;
        }
        if (left_boundary && j < low.size() && low[j] == '(') {
            out.push_back(j + 1);
        }
        pos = after;
    }
    return out;
}

struct Literal {
    bool found = false;
    std::string body;
};

// The string literal starting at or after `i` (just past a '('). Keeps escape
// pairs intact so count_typed_chars can read them; unterminated means not found.
Literal read_literal(const std::string& line, std::size_t i) {
    const std::size_t n = line.size();
    while (i < n && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    if (i >= n || (line[i] != '"' && line[i] != '\'')) {
        return {};
    }
    const char quote = line[i];
    ++i;
    Literal out;
    while (i < n) {
        const char c = line[i];
        if (c == '\\' && i + 1 < n) {
            out.body.push_back(c);
            out.body.push_back(line[i + 1]);
            i += 2;
            continue;
        }
        if (c == quote) {
            out.found = true;
            return out;
        }
        out.body.push_back(c);
        ++i;
    }
    return {};  // unterminated: treat as unreadable, not as empty
}

struct Number {
    bool found = false;
    long value = 0;
};

Number read_number(const std::string& line, std::size_t i) {
    const std::size_t n = line.size();
    while (i < n && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    if (i >= n || !std::isdigit(static_cast<unsigned char>(line[i]))) {
        return {};
    }
    Number out;
    out.found = true;
    int digits = 0;
    while (i < n && std::isdigit(static_cast<unsigned char>(line[i])) && digits < 12) {
        out.value = out.value * 10 + (line[i] - '0');
        ++i;
        ++digits;
    }
    return out;
}

std::string normalise_os(const std::string& raw) {
    const std::string v = to_lower(raw);
    if (v.find("win") != std::string::npos) {
        return "Windows";
    }
    if (v.find("mac") != std::string::npos || v.find("osx") != std::string::npos ||
        v.find("darwin") != std::string::npos) {
        return "macOS";
    }
    if (v.find("lin") != std::string::npos || v.find("nix") != std::string::npos ||
        v.find("ubuntu") != std::string::npos || v.find("debian") != std::string::npos) {
        return "Linux";
    }
    return "";
}

struct DangerPattern {
    const char* needle;  // lowercase
    DangerFlag::Kind kind;
    const char* plain;
};

// Distinctive substrings only, to keep false positives low. A match is a flag,
// never a block: the panel names the risk and the operator decides.
const DangerPattern kDangerPatterns[] = {
    {"invoke-webrequest", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"iwr ", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"invoke-expression", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"iex(", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"iex ", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"downloadstring", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"downloadfile", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"certutil -urlcache", DangerFlag::Kind::DownloadExec, "downloads and runs code"},
    {"bitsadmin /transfer", DangerFlag::Kind::DownloadExec, "downloads and runs code"},

    {"-enc ", DangerFlag::Kind::EncodedExec, "runs base64-encoded code"},
    {"-encodedcommand", DangerFlag::Kind::EncodedExec, "runs base64-encoded code"},
    {"frombase64string", DangerFlag::Kind::EncodedExec, "runs base64-encoded code"},

    {"set-mppreference", DangerFlag::Kind::AvTamper, "weakens antivirus or firewall"},
    {"add-mppreference", DangerFlag::Kind::AvTamper, "weakens antivirus or firewall"},
    {"netsh advfirewall", DangerFlag::Kind::AvTamper, "weakens antivirus or firewall"},
    {"disablerealtimemonitoring", DangerFlag::Kind::AvTamper, "weakens antivirus or firewall"},

    {"schtasks /create", DangerFlag::Kind::Persistence, "installs itself to run again later"},
    {"currentversion\\run", DangerFlag::Kind::Persistence, "installs itself to run again later"},
    {"new-itemproperty", DangerFlag::Kind::Persistence, "installs itself to run again later"},
    {"crontab ", DangerFlag::Kind::Persistence, "installs itself to run again later"},

    {"mimikatz", DangerFlag::Kind::CredAccess, "reads stored credentials"},
    {"sekurlsa", DangerFlag::Kind::CredAccess, "reads stored credentials"},
    {"reg save hklm\\sam", DangerFlag::Kind::CredAccess, "reads stored credentials"},
    {"vaultcmd", DangerFlag::Kind::CredAccess, "reads stored credentials"},

    {"rm -rf", DangerFlag::Kind::Destructive, "deletes or wipes files"},
    {"del /f", DangerFlag::Kind::Destructive, "deletes or wipes files"},
    {"rmdir /s", DangerFlag::Kind::Destructive, "deletes or wipes files"},
    {"cipher /w", DangerFlag::Kind::Destructive, "deletes or wipes files"},
    {"remove-item -recurse", DangerFlag::Kind::Destructive, "deletes or wipes files"},
};

int clamp_runtime(long v) {
    if (v < 0) {
        return 0;
    }
    if (v > kMaxRuntimeMs) {
        return kMaxRuntimeMs;
    }
    return static_cast<int>(v);
}

} // namespace

const char* danger_kind_name(DangerFlag::Kind kind) {
    switch (kind) {
        case DangerFlag::Kind::DownloadExec: return "download-and-run";
        case DangerFlag::Kind::EncodedExec:  return "encoded execution";
        case DangerFlag::Kind::AvTamper:     return "defence tampering";
        case DangerFlag::Kind::Persistence:  return "persistence";
        case DangerFlag::Kind::CredAccess:   return "credential access";
        case DangerFlag::Kind::Destructive:  return "destructive";
    }
    return "risk";
}

PayloadSummary summarize(const std::string& source) {
    PayloadSummary s;

    // Nothing to summarise: an answer the screen words as "could not read it",
    // never as a tidy empty summary.
    if (trim(source).empty()) {
        return s;
    }
    s.ok = true;

    // Accumulators kept as long until they are clamped into the summary.
    long runtime = 0;
    long keystrokes = 0;
    long unresolved = 0;
    int per_char_ms = kDefaultPerCharMs;

    std::string explicit_target;  // from @target, which wins over inference
    std::string first_comment;    // fallback title if no @title
    std::string first_code;       // fallback title if there is no comment at all

    int win = 0;
    int mac = 0;
    int lin = 0;

    bool in_block = false;
    int line_no = 0;

    std::size_t start = 0;
    while (start <= source.size()) {
        std::size_t end = source.find('\n', start);
        if (end == std::string::npos) {
            end = source.size();
        }
        std::string line = source.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        start = end + 1;
        ++line_no;

        // --- comments: block (/* ... */ opened at line start) and // lines ---
        std::string comment_text;
        bool is_comment = false;
        if (in_block) {
            is_comment = true;
            const std::size_t close = line.find("*/");
            comment_text = (close == std::string::npos) ? line : line.substr(0, close);
            if (close != std::string::npos) {
                in_block = false;
            }
        }
        else {
            const std::string trimmed = trim(line);
            if (trimmed.rfind("//", 0) == 0) {
                is_comment = true;
                comment_text = trimmed.substr(2);
            }
            else if (trimmed.rfind("/*", 0) == 0) {
                is_comment = true;
                const std::size_t close = trimmed.find("*/", 2);
                if (close == std::string::npos) {
                    in_block = true;
                    comment_text = trimmed.substr(2);
                }
                else {
                    comment_text = trimmed.substr(2, close - 2);
                }
            }
        }

        if (is_comment) {
            std::string text = trim(comment_text);
            // Block-comment continuation lines often lead with '*'.
            if (!text.empty() && text[0] == '*') {
                text = trim(text.substr(1));
            }
            if (text.empty()) {
                continue;
            }
            if (text[0] == '@') {
                // @key value  (or @key: value)
                std::size_t k = 1;
                while (k < text.size() && (std::isalnum(static_cast<unsigned char>(text[k])) ||
                                           text[k] == '_' || text[k] == '-')) {
                    ++k;
                }
                const std::string key = to_lower(text.substr(1, k - 1));
                std::string value = text.substr(k);
                if (!value.empty() && value[0] == ':') {
                    value.erase(0, 1);
                }
                value = trim(value);
                if (key == "title" && s.title.empty()) {
                    s.title = value;
                }
                else if (key == "category" && s.category.empty()) {
                    s.category = value;
                }
                else if ((key == "desc" || key == "description") && s.description.empty()) {
                    s.description = value;
                }
                else if (key == "target" && explicit_target.empty()) {
                    explicit_target = value;
                }
            }
            else if (first_comment.empty()) {
                first_comment = text;
            }
            continue;
        }

        // --- a line of code ----------------------------------------------------
        const std::string trimmed = trim(line);
        if (trimmed.empty()) {
            continue;
        }
        if (first_code.empty()) {
            first_code = trimmed;
        }
        const std::string low = to_lower(line);

        // layout("us")
        if (s.layout.empty()) {
            for (std::size_t at : find_calls(low, "layout")) {
                const Literal lit = read_literal(line, at);
                if (lit.found && !lit.body.empty()) {
                    s.layout = to_lower(trim(lit.body));
                    break;
                }
            }
        }

        // typingSpeed(typeDelay, jitter) -> per-character cost
        for (std::size_t at : find_calls(low, "typingspeed")) {
            const Number num = read_number(line, at);
            if (num.found) {
                long v = num.value;
                if (v < 0) {
                    v = 0;
                }
                if (v > 1000) {
                    v = 1000;
                }
                per_char_ms = static_cast<int>(v);
                break;
            }
        }

        // type("...") -> typed characters, and the cost of typing them
        for (std::size_t at : find_calls(low, "type")) {
            const Literal lit = read_literal(line, at);
            if (lit.found) {
                const int chars = count_typed_chars(lit.body);
                keystrokes += chars;
                runtime += static_cast<long>(chars) * per_char_ms;
            }
            else {
                ++unresolved;  // type(variable) -- cannot be read statically
            }
        }

        // press("GUI r") -> one chord
        for (std::size_t at : find_calls(low, "press")) {
            (void)at;
            keystrokes += 1;
            runtime += kPressMs;
        }

        // delay(ms)
        for (std::size_t at : find_calls(low, "delay")) {
            const Number num = read_number(line, at);
            if (num.found) {
                runtime += num.value;
            }
            else {
                ++unresolved;  // delay(computed) -- cannot be read statically
            }
        }

        // A loop makes every count above unreliable: say so rather than report
        // a total that assumes one pass.
        if (!find_calls(low, "for").empty() || !find_calls(low, "while").empty()) {
            ++unresolved;
        }

        // --- danger lens: one flag per kind per line ---------------------------
        unsigned seen_this_line = 0;
        for (const DangerPattern& dp : kDangerPatterns) {
            if (s.dangers.size() >= kMaxDangers) {
                break;
            }
            const unsigned bit = 1u << static_cast<unsigned>(dp.kind);
            if (seen_this_line & bit) {
                continue;
            }
            if (low.find(dp.needle) != std::string::npos) {
                s.dangers.push_back({dp.kind, dp.plain, line_no});
                seen_this_line |= bit;
            }
        }

        // Signals for target-OS inference.
        if (low.find("powershell") != std::string::npos || low.find("cmd.exe") != std::string::npos ||
            low.find("cmd /c") != std::string::npos || low.find("gui r") != std::string::npos) {
            ++win;
        }
        if (low.find("gui space") != std::string::npos || low.find("osascript") != std::string::npos ||
            low.find("open -a") != std::string::npos || low.find("spotlight") != std::string::npos) {
            ++mac;
        }
        if (low.find("/bin/bash") != std::string::npos || low.find("gnome-terminal") != std::string::npos ||
            low.find("xterm") != std::string::npos || low.find("ctrl alt t") != std::string::npos) {
            ++lin;
        }
    }

    // Title: @title, else the first human comment, else the first line of code.
    if (s.title.empty()) {
        s.title = !first_comment.empty() ? first_comment : first_code;
    }

    // Target: an explicit @target wins; otherwise infer only when one OS leads.
    if (!explicit_target.empty()) {
        s.target_os = normalise_os(explicit_target);
    }
    else if (win > mac && win > lin) {
        s.target_os = "Windows";
    }
    else if (mac > win && mac > lin) {
        s.target_os = "macOS";
    }
    else if (lin > win && lin > mac) {
        s.target_os = "Linux";
    }

    s.keystrokes = keystrokes > kMaxKeystrokes ? kMaxKeystrokes : static_cast<int>(keystrokes);
    s.est_runtime_ms = clamp_runtime(runtime);
    s.unresolved_lines =
        unresolved > kMaxKeystrokes ? kMaxKeystrokes : static_cast<int>(unresolved);
    return s;
}

const char* rehearsal_kind_name(RehearsalStep::Kind kind) {
    switch (kind) {
        case RehearsalStep::Kind::Type:   return "type";
        case RehearsalStep::Kind::Press:  return "press";
        case RehearsalStep::Kind::Delay:  return "delay";
        case RehearsalStep::Kind::Layout: return "layout";
    }
    return "step";
}

std::vector<RehearsalStep> rehearse(const std::string& source) {
    std::vector<RehearsalStep> out;
    if (trim(source).empty()) {
        return out;
    }

    // Bounded like summarize()'s totals: a pathological file cannot grow the
    // timeline without limit. 4096 played actions is far past any real payload.
    constexpr std::size_t kMaxSteps = 4096;

    // typingSpeed() sets the per-character cost for the type() calls that FOLLOW
    // it, so it is applied in source order rather than up front.
    int per_char_ms = kDefaultPerCharMs;
    long at = 0;  // cumulative timeline position, clamped into each step

    // One recognised call on a line, with where it sits, so a line that does
    // several things plays them left to right (type then press, not all the
    // types then all the presses, which is what summarize()'s per-kind loops
    // would give -- fine for a total, wrong for a replay).
    enum Verb { VLayout, VSpeed, VType, VPress, VDelay };
    struct Call {
        std::size_t pos;
        Verb verb;
    };

    bool in_block = false;
    int line_no = 0;

    std::size_t start = 0;
    while (start <= source.size() && out.size() < kMaxSteps) {
        std::size_t end = source.find('\n', start);
        if (end == std::string::npos) {
            end = source.size();
        }
        std::string line = source.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        start = end + 1;
        ++line_no;

        // Comments carry no played keystrokes; the Inspector is where @tags and
        // the honest unknowns are surfaced, so here they are simply skipped.
        const std::string trimmed = trim(line);
        if (in_block) {
            if (line.find("*/") != std::string::npos) {
                in_block = false;
            }
            continue;
        }
        if (trimmed.rfind("//", 0) == 0) {
            continue;
        }
        if (trimmed.rfind("/*", 0) == 0) {
            if (trimmed.find("*/", 2) == std::string::npos) {
                in_block = true;
            }
            continue;
        }
        if (trimmed.empty()) {
            continue;
        }

        const std::string low = to_lower(line);
        std::vector<Call> calls;
        const auto gather = [&](const char* name, Verb verb) {
            for (std::size_t at_call : find_calls(low, name)) {
                calls.push_back({at_call, verb});
            }
        };
        gather("layout", VLayout);
        gather("typingspeed", VSpeed);
        gather("type", VType);
        gather("press", VPress);
        gather("delay", VDelay);
        std::sort(calls.begin(), calls.end(),
                  [](const Call& a, const Call& b) { return a.pos < b.pos; });

        for (const Call& c : calls) {
            if (out.size() >= kMaxSteps) {
                break;
            }
            switch (c.verb) {
                case VSpeed: {
                    const Number num = read_number(line, c.pos);
                    if (num.found) {
                        long v = num.value;
                        if (v < 0) {
                            v = 0;
                        }
                        if (v > 1000) {
                            v = 1000;
                        }
                        per_char_ms = static_cast<int>(v);
                    }
                    break;  // a setting, not a played keystroke
                }
                case VLayout: {
                    const Literal lit = read_literal(line, c.pos);
                    if (lit.found && !lit.body.empty()) {
                        RehearsalStep s;
                        s.kind = RehearsalStep::Kind::Layout;
                        s.text = to_lower(trim(lit.body));
                        s.at_ms = clamp_runtime(at);
                        s.line = line_no;
                        out.push_back(s);
                    }
                    break;
                }
                case VType: {
                    const Literal lit = read_literal(line, c.pos);
                    RehearsalStep s;
                    s.kind = RehearsalStep::Kind::Type;
                    s.at_ms = clamp_runtime(at);
                    s.line = line_no;
                    if (lit.found) {
                        s.text = lit.body;
                        s.dur_ms = count_typed_chars(lit.body) * per_char_ms;
                    }
                    else {
                        s.resolved = false;  // type(variable): cannot be read
                    }
                    at += s.dur_ms;
                    out.push_back(s);
                    break;
                }
                case VPress: {
                    const Literal lit = read_literal(line, c.pos);
                    RehearsalStep s;
                    s.kind = RehearsalStep::Kind::Press;
                    s.at_ms = clamp_runtime(at);
                    s.dur_ms = kPressMs;
                    s.line = line_no;
                    if (lit.found) {
                        s.text = trim(lit.body);
                    }
                    else {
                        s.resolved = false;  // press(variable)
                    }
                    at += kPressMs;
                    out.push_back(s);
                    break;
                }
                case VDelay: {
                    const Number num = read_number(line, c.pos);
                    RehearsalStep s;
                    s.kind = RehearsalStep::Kind::Delay;
                    s.at_ms = clamp_runtime(at);
                    s.line = line_no;
                    if (num.found) {
                        s.dur_ms = clamp_runtime(num.value);
                        at += num.value;
                    }
                    else {
                        s.resolved = false;  // delay(computed)
                    }
                    out.push_back(s);
                    break;
                }
            }
            if (at > kMaxRuntimeMs) {
                at = kMaxRuntimeMs;
            }
        }
    }
    return out;
}

} // namespace service
