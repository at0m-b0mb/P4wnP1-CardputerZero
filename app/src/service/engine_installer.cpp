/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "engine_installer.h"
#include "dev_env.h"
#include "text_bounds.h"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <pwd.h>
#include <sstream>

namespace service::engine {
namespace {

constexpr const char* kBundleDir = "/usr/share/p4wnp1_panel/engine";
constexpr const char* kHelper = "/usr/lib/p4wnp1_panel/install-engine";
// By full path, never through PATH: a sudo found earlier on a PATH the
// session can change would receive the password.
constexpr const char* kSudo = "/usr/bin/sudo";
constexpr const char* kDpkgQuery = "/usr/bin/dpkg-query";
constexpr std::size_t kMaxHelperLine = 2048;

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

// A small non-negative number out of text we did not write: a percentage from
// apt, a size from the manifest. atoi/atol leave an out-of-range value
// undefined; this stops at the limit instead. -1 when there is no number.
long bounded_number(const std::string& s, long limit) {
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return -1;
    long v = 0;
    for (; i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])); ++i) {
        v = v * 10 + (s[i] - '0');
        if (v > limit) return limit;
    }
    return v;
}

std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// Run argv with no shell, return its stdout and exit code. Short commands
// only (dpkg-query, sudo -n): it blocks.
std::string run_capture(const std::vector<std::string>& argv, int* code) {
    *code = -1;
    int fds[2];
    if (argv.empty() || pipe(fds) != 0) return {};
    // Built before fork: the panel is multi-threaded, and the child of a
    // threaded process should do as little as possible before exec.
    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return {};
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDERR_FILENO);
        }
        ::close(fds[0]);
        ::close(fds[1]);
#ifdef __linux__
        close_range(3, ~0U, 0);
#endif
        execvp(args[0], args.data());
        _exit(127);
    }
    ::close(fds[1]);
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = ::read(fds[0], buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    ::close(fds[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) == pid && WIFEXITED(status)) *code = WEXITSTATUS(status);
    return out;
}

// dpkg's verrevcmp: letters sort before non-letters, '~' before everything
// (even the end of the string), digit runs compare as numbers.
int order(char c) {
    if (std::isdigit(static_cast<unsigned char>(c))) return 0;
    if (std::isalpha(static_cast<unsigned char>(c))) return c;
    if (c == '~') return -1;
    if (c) return c + 256;
    return 0;
}

int verrevcmp(const char* a, const char* b) {
    while (*a || *b) {
        int first_diff = 0;
        while ((*a && !std::isdigit(static_cast<unsigned char>(*a))) ||
               (*b && !std::isdigit(static_cast<unsigned char>(*b)))) {
            const int ac = order(*a);
            const int bc = order(*b);
            if (ac != bc) return ac - bc;
            if (*a) ++a;
            if (*b) ++b;
        }
        while (*a == '0') ++a;
        while (*b == '0') ++b;
        while (std::isdigit(static_cast<unsigned char>(*a)) &&
               std::isdigit(static_cast<unsigned char>(*b))) {
            if (!first_diff) first_diff = *a - *b;
            ++a;
            ++b;
        }
        if (std::isdigit(static_cast<unsigned char>(*a))) return 1;
        if (std::isdigit(static_cast<unsigned char>(*b))) return -1;
        if (first_diff) return first_diff;
    }
    return 0;
}

struct Parts {
    long epoch{0};
    std::string upstream;
    std::string revision;
};

Parts split_version(const std::string& v) {
    Parts p;
    std::string rest = v;
    const auto colon = rest.find(':');
    if (colon != std::string::npos) {
        p.epoch = std::max(0L, bounded_number(rest.substr(0, colon), 1000000L));
        rest = rest.substr(colon + 1);
    }
    const auto dash = rest.rfind('-');
    if (dash != std::string::npos) {
        p.revision = rest.substr(dash + 1);
        rest = rest.substr(0, dash);
    }
    p.upstream = rest;
    return p;
}

} // namespace

Bundle parse_manifest(const std::string& text) {
    Bundle b;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "package" && !value.empty()) b.package = value;
        else if (key == "version") b.version = value;
        else if (key == "sha256") b.sha256 = value;
        else if (key == "size_kb") b.size_kb = std::max(0L, bounded_number(value, 100000000L));
        else if (key == "depends") b.depends = split_ws(value);
    }
    b.present = !b.version.empty() && b.sha256.size() == 64;
    return b;
}

Bundle read_bundle() {
    const char* env = dev_getenv("P4WNP1_ENGINE_DIR");
    const std::string dir = env && env[0] ? env : kBundleDir;
    std::ifstream f(dir + "/engine.manifest");
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    Bundle b = parse_manifest(ss.str());
    // The manifest without the file it describes is no bundle at all.
    if (b.present && access((dir + "/p4wnp1-aloa.deb").c_str(), R_OK) != 0) b.present = false;
    return b;
}

std::string installed_version() {
    if (const char* fake = dev_getenv("P4WNP1_ENGINE_INSTALLED")) return fake;
    int code = 0;
    const std::string out = run_capture(
        {kDpkgQuery, "-W", "-f=${db:Status-Abbrev}|${Version}", "p4wnp1-aloa"}, &code);
    if (code != 0) return {};
    const auto bar = out.find('|');
    if (bar == std::string::npos) return {};
    // "ii " is installed and configured; "rc" (removed, config left), "iU"
    // (unpacked, not configured) and the rest all mean: not usable.
    if (out.compare(0, 2, "ii") != 0) return {};
    return trim(out.substr(bar + 1));
}

int compare_versions(const std::string& a, const std::string& b) {
    const Parts pa = split_version(a);
    const Parts pb = split_version(b);
    if (pa.epoch != pb.epoch) return pa.epoch < pb.epoch ? -1 : 1;
    int r = verrevcmp(pa.upstream.c_str(), pb.upstream.c_str());
    if (r) return r < 0 ? -1 : 1;
    r = verrevcmp(pa.revision.c_str(), pb.revision.c_str());
    return r < 0 ? -1 : (r > 0 ? 1 : 0);
}

Need need(const Bundle& bundle, const std::string& installed) {
    if (!bundle.present) return Need::None;
    if (installed.empty()) return Need::Install;
    return compare_versions(installed, bundle.version) < 0 ? Need::Update : Need::None;
}

std::vector<std::pair<std::string, bool>> dependency_status(const std::vector<std::string>& names) {
    std::vector<std::pair<std::string, bool>> out;
    if (const char* fake = dev_getenv("P4WNP1_ENGINE_MISSING")) {
        const std::string missing = std::string(",") + fake + ",";
        for (const auto& n : names) {
            out.emplace_back(n, missing.find("," + n + ",") == std::string::npos);
        }
        return out;
    }
    std::vector<std::string> argv{kDpkgQuery, "-W", "-f=${Package} ${db:Status-Status}\\n"};
    argv.insert(argv.end(), names.begin(), names.end());
    int code = 0;
    const std::string text = run_capture(argv, &code);  // exit 1 when any is unknown: fine
    std::istringstream in(text);
    std::string line;
    std::vector<std::string> installed;
    while (std::getline(in, line)) {
        const auto parts = split_ws(line);
        if (parts.size() >= 2 && parts[1] == "installed") {
            // dpkg-query prints an arch suffix for multi-arch packages.
            installed.push_back(parts[0].substr(0, parts[0].find(':')));
        }
    }
    for (const auto& n : names) {
        bool here = false;
        for (const auto& i : installed) here = here || i == n;
        out.emplace_back(n, here);
    }
    return out;
}

bool sudo_without_password() {
    if (const char* fake = dev_getenv("P4WNP1_ENGINE_SUDO_NOPASS")) return fake[0] == '1';
    int code = 0;
    run_capture({kSudo, "-n", "-k", "true"}, &code);
    return code == 0;
}

std::string current_user() {
    if (const passwd* pw = getpwuid(getuid())) return pw->pw_name;
    const char* u = std::getenv("USER");
    return u ? u : "";
}

std::vector<std::string> install_command() {
    if (const char* cmd = dev_getenv("P4WNP1_ENGINE_INSTALL_CMD")) return split_ws(cmd);
    // -k: always ask (never a cached ticket from another program), -S: the
    // password on stdin, -p "": no prompt text in the output we parse.
    return {kSudo, "-S", "-k", "-p", "", "--", kHelper};
}

Event parse_line(const std::string& raw) {
    Event e;
    // The helper is ours and runs as root, but what it relays is apt's text.
    // A line longer than any it prints is cut before anything is made of it:
    // three megabytes of failure text froze the card for 90 s.
    const std::string line = trim(raw.size() > kMaxHelperLine ? raw.substr(0, kMaxHelperLine) : raw);
    if (line.compare(0, 3, "P4 ") != 0) return e;
    std::istringstream in(line.substr(3));
    std::string kind;
    in >> kind;
    std::string rest;
    std::getline(in, rest);
    rest = trim(rest);
    const auto first_word = [&](std::string& tail) {
        const auto sp = rest.find(' ');
        std::string w = rest.substr(0, sp);
        tail = sp == std::string::npos ? "" : trim(rest.substr(sp + 1));
        return w;
    };
    std::string tail;
    if (kind == "hello") {
        e.kind = Event::Kind::Hello;
    } else if (kind == "missing") {
        e.kind = Event::Kind::Missing;
        e.list = split_ws(rest);
    } else if (kind == "step") {
        e.kind = Event::Kind::Step;
        e.word = first_word(tail);
    } else if (kind == "dl") {
        e.kind = Event::Kind::Download;
        e.percent = static_cast<int>(bounded_number(first_word(tail), 100));
        e.text = tail;
    } else if (kind == "pm") {
        e.kind = Event::Kind::Package;
        e.word = first_word(tail);
        rest = tail;
        e.percent = static_cast<int>(bounded_number(first_word(tail), 100));
        e.text = tail;
    } else if (kind == "done") {
        e.kind = Event::Kind::Done;
        e.word = first_word(tail);
    } else if (kind == "reboot") {
        e.kind = Event::Kind::Reboot;
        e.word = first_word(tail);
    } else if (kind == "fail") {
        e.kind = Event::Kind::Fail;
        e.word = first_word(tail);
        e.text = tail;
    }
    if (e.percent > 100) e.percent = 100;
    e.word = clip_text(e.word, 96);
    e.text = clip_text(e.text);
    if (e.list.size() > 64) e.list.resize(64);
    for (auto& item : e.list) item = clip_text(item, 96);
    return e;
}

Failure explain_failure(const std::string& code, const std::string& fallback) {
    if (code == "offline") return {"No internet", "Some packages have to download. Connect Wi-Fi, then try again."};
    if (code == "busy") return {"Another install is running", "Wait a minute, then try again."};
    if (code == "space") return {"The device is full", "Free some space, then try again."};
    if (code == "corrupt") return {"The engine file is damaged", "Reinstall P4wnP1 from the store."};
    if (code == "nobundle") return {"No engine in this copy", "Reinstall P4wnP1 from the store."};
    if (code == "nostart") return {"The engine did not start", "Restart the Cardputer. It starts by itself."};
    if (code == "dpkgbroken") return {"Another package is half-installed", "Run sudo dpkg --configure -a, then try again."};
    if (code == "sudo") return {"This account cannot install", "Sign in with an account that can use sudo."};
    std::string advice = fallback.empty() ? "Try again. The log says what happened." : fallback;
    if (!advice.empty()) advice[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(advice[0])));
    if (advice.back() != '.') advice += '.';
    return {"The install stopped", advice};
}

SudoRefusal classify_sudo_error(const std::string& err, int exit_code, bool said_hello) {
    if (said_hello || exit_code == 0) return SudoRefusal::None;
    if (err.find("not in the sudoers") != std::string::npos ||
        err.find("is not allowed to") != std::string::npos ||
        err.find("may not run sudo") != std::string::npos) {
        return SudoRefusal::NotAllowed;
    }
    if (err.find("incorrect password") != std::string::npos ||
        err.find("Sorry, try again") != std::string::npos ||
        err.find("no password was provided") != std::string::npos ||
        err.find("a password is required") != std::string::npos) {
        return SudoRefusal::WrongPassword;
    }
    return SudoRefusal::Other;
}

} // namespace service::engine
