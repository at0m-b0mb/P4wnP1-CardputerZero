/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "network_custody_runtime.h"

#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/stat.h>

#if defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(__linux__)
#include <csignal>
#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace service::netcustody {
namespace {

constexpr const char* kUnit = "NetworkManager.service";

#if defined(__linux__)
std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) {
        return {};
    }
    const std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
#endif

bool contains_ci(const std::string& haystack, const char* needle) {
    const std::string n(needle);
    if (n.empty() || haystack.size() < n.size()) {
        return false;
    }
    for (std::size_t i = 0; i + n.size() <= haystack.size(); ++i) {
        std::size_t j = 0;
        for (; j < n.size(); ++j) {
            const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i + j])));
            const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(n[j])));
            if (a != b) {
                break;
            }
        }
        if (j == n.size()) {
            return true;
        }
    }
    return false;
}

// Rejected because it needed privileges, rather than because the service was
// not there. polkit's wording differs from sudo's, and both differ from a
// plain EPERM, so all three are matched.
bool looks_like_permission(const CommandResult& r) {
    return contains_ci(r.output, "permission denied") ||
           contains_ci(r.output, "access denied") ||
           contains_ci(r.output, "interactive authentication required") ||
           contains_ci(r.output, "authentication is required") ||
           contains_ci(r.output, "must be root");
}

#if defined(__linux__)
// How long one systemctl may take before it is killed and reported as a
// failure. This runs on the UI thread, and `systemctl stop` waits for the
// unit's own stop timeout -- 90 s by default -- so without a limit a wedged
// NetworkManager froze the panel for a minute and a half.
constexpr int kCommandDeadlineMs = 10000;

std::int64_t now_ms() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// waitpid, retried on EINTR. Returns the pid, 0 (still running, WNOHANG) or -1.
pid_t wait_child(pid_t pid, int* status, int flags) {
    for (;;) {
        const pid_t r = waitpid(pid, status, flags);
        if (r < 0 && errno == EINTR) {
            continue;
        }
        return r;
    }
}

CommandResult run_real(const std::vector<std::string>& argv) {
    CommandResult out;
    if (argv.empty()) {
        return out;
    }

    // Everything allocated BEFORE the child exists. The panel is
    // multithreaded (the mirror's socket thread), and a fork()ed child of a
    // threaded process may only call async-signal-safe functions: building a
    // std::vector there could deadlock on a malloc lock another thread held
    // at the moment of the fork. posix_spawnp does the fork-and-exec safely.
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& a : argv) {
        cargv.push_back(const_cast<char*>(a.c_str()));
    }
    cargv.push_back(nullptr);

    int fds[2];
    // Close-on-exec, so neither end leaks into the command; the dup2s below
    // give it its own stdout and stderr.
    if (pipe2(fds, O_CLOEXEC) != 0) {
        return out;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    // Both streams go down the pipe: a failure's reason is usually on stderr,
    // and it is the reason we most want to show the operator.
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    // And nothing else of ours: the framebuffer, the keyboard, curl's
    // sockets and the mirror's listener are not systemctl's business.
    posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
#endif

    pid_t pid = 0;
    const int spawned = posix_spawnp(&pid, cargv[0], &actions, nullptr, cargv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (spawned != 0) {
        close(fds[0]);
        out.ran = false;
        out.output = "command not found: " + argv[0];
        return out;
    }

    const std::int64_t deadline = now_ms() + kCommandDeadlineMs;
    bool timed_out = false;
    std::string collected;
    std::array<char, 512> buf{};
    for (;;) {
        const std::int64_t left = deadline - now_ms();
        if (left <= 0) {
            timed_out = true;
            break;
        }
        pollfd pfd{fds[0], POLLIN, 0};
        const int ready = poll(&pfd, 1, static_cast<int>(left));
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready < 0) {
            break;
        }
        if (ready == 0) {
            timed_out = true;
            break;
        }
        const ssize_t n = read(fds[0], buf.data(), buf.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;  // EOF: the command closed its output
        }
        collected.append(buf.data(), static_cast<std::size_t>(n));
    }
    close(fds[0]);

    // The output closing is not the command ending: wait for that too, still
    // inside the deadline.
    int status = 0;
    pid_t reaped = 0;
    while (!timed_out) {
        reaped = wait_child(pid, &status, WNOHANG);
        if (reaped != 0) {
            break;
        }
        if (now_ms() >= deadline) {
            timed_out = true;
            break;
        }
        usleep(10 * 1000);
    }
    if (timed_out) {
        kill(pid, SIGKILL);
        wait_child(pid, &status, 0);
        out.ran = true;
        out.exit_code = -1;
        out.output = argv[0] + " did not finish within " +
                     std::to_string(kCommandDeadlineMs / 1000) + " s";
        return out;
    }
    if (reaped < 0) {
        // Never read an untouched status of 0 as success.
        out.ran = true;
        out.exit_code = -1;
        out.output = "could not collect " + argv[0] + "'s exit status";
        return out;
    }

    out.output = trim(collected);
    if (WIFEXITED(status)) {
        out.exit_code = WEXITSTATUS(status);
        // 127 is the shell convention for "could not exec", which is not the
        // same as the command running and failing.
        out.ran = out.exit_code != 127;
        if (!out.ran) {
            out.output = "command not found: " + argv[0];
        }
    }
    else {
        out.exit_code = -1;
        out.ran = true;
        out.output = out.output.empty() ? "terminated by a signal" : out.output;
    }
    return out;
}
#else
CommandResult run_unsupported(const std::vector<std::string>& argv) {
    CommandResult out;
    out.ran = false;
    out.exit_code = -1;
    out.output = "not a Linux device, so there is no " +
                 (argv.empty() ? std::string("service manager") : argv[0]);
    return out;
}
#endif

// Our record is a plain file. A link or anything else at that name is not a
// record we wrote (see write_marker), so it does not count as one: following
// it would let a link to any existing file say "networking is borrowed".
bool marker_exists(const std::string& path) {
    struct stat st {};
    return !path.empty() && lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// Best effort mkdir -p for the marker's directory. /run/<something> usually
// does not exist yet on first use.
void ensure_parent(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        return;
    }
    const std::string dir = path.substr(0, slash);
    struct stat st {};
    if (stat(dir.c_str(), &st) == 0) {
        return;
    }
    mkdir(dir.c_str(), 0755);
}

// The record lives in /run/p4wnp1-panel, which every member of the sudo group
// may write. So the name can already be there as a link someone else made,
// and opening it the ordinary way would truncate whatever the link points at
// with this user's rights. O_NOFOLLOW refuses a link; the unlink first clears
// a stale one, and a record that is already ours is simply rewritten.
bool write_marker(const std::string& path) {
    static const char kNote[] = "networkmanager stopped by the P4wnP1 panel\n";
#if defined(__linux__) || defined(__APPLE__)
    struct stat st {};
    if (lstat(path.c_str(), &st) == 0 && !S_ISREG(st.st_mode)) {
        unlink(path.c_str());
    }
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) {
        return false;
    }
    const bool ok = write(fd, kNote, sizeof(kNote) - 1) == static_cast<ssize_t>(sizeof(kNote) - 1);
    const int saved = errno;
    close(fd);
    errno = saved;
    return ok;
#else
    std::ofstream f(path, std::ios::trunc);
    if (!f) {
        return false;
    }
    f << kNote;
    return static_cast<bool>(f);
#endif
}

} // namespace

const char* default_marker_path() {
    return "/run/p4wnp1-panel/networkmanager-borrowed";
}

Effects system_effects() {
    Effects fx;
#if defined(__linux__)
    fx.run = run_real;
#else
    fx.run = run_unsupported;
#endif
    fx.marker_path = default_marker_path();
    return fx;
}

const char* step_name(Step step) {
    switch (step) {
        case Step::WriteMarker:          return "record that networking is borrowed";
        case Step::StopNetworkManager:   return "stop NetworkManager";
        case Step::StartNetworkManager:  return "start NetworkManager";
        case Step::ClearMarker:          return "clear the borrowed record";
        case Step::Nothing:
        default:                         return "nothing";
    }
}

Reading observe(const Effects& fx, bool want_armed) {
    Reading reading;
    reading.observed.want_armed = want_armed;
    reading.observed.marker_present = marker_exists(fx.marker_path);

    // `is-active` exits non-zero when the unit is not running, which is an
    // answer and not an error. A command that could not run at all is a
    // different thing entirely, and is recorded as such.
    const CommandResult r = fx.run({"systemctl", "is-active", "--quiet", kUnit});
    reading.nm_known = r.ran;
    reading.observed.nm_running = r.ran && r.exit_code == 0;
    if (!r.ran) {
        reading.why = r.output.empty() ? "could not ask whether NetworkManager is running"
                                       : r.output;
    }
    return reading;
}

Outcome apply(const Effects& fx, const Plan& plan) {
    Outcome out;
    out.ok = true;

    for (int i = 0; i < plan.count; ++i) {
        const Step step = plan.steps[i];
        if (step == Step::Nothing) {
            continue;
        }

        if (fx.dry_run) {
            out.did.push_back(std::string("would ") + step_name(step));
            continue;
        }

        switch (step) {
            case Step::WriteMarker: {
                ensure_parent(fx.marker_path);
                if (!write_marker(fx.marker_path)) {
                    out.ok = false;
                    out.error = "could not record the borrow at " + fx.marker_path;
                    // Writing the marker is the step that makes stopping safe,
                    // so failing it must stop the whole plan. Carrying on would
                    // stop NetworkManager with nothing on disk saying we did.
                    out.needs_root = errno == EACCES || errno == EPERM;
                    out.failed_step = step;
                    return out;
                }
                out.changed = true;
                out.did.push_back(step_name(step));
                break;
            }
            case Step::ClearMarker: {
                if (marker_exists(fx.marker_path) && std::remove(fx.marker_path.c_str()) != 0) {
                    out.ok = false;
                    out.error = "could not clear the borrow record at " + fx.marker_path;
                    out.needs_root = errno == EACCES || errno == EPERM;
                    out.failed_step = step;
                    return out;
                }
                out.changed = true;
                out.did.push_back(step_name(step));
                break;
            }
            case Step::StopNetworkManager:
            case Step::StartNetworkManager: {
                const char* verb = step == Step::StopNetworkManager ? "stop" : "start";
                // Never prompt: there is no one at a terminal to answer, and a
                // polkit agent asking would only stall until the deadline.
                const CommandResult r = fx.run({"systemctl", verb, "--no-ask-password", kUnit});
                if (!r.ran) {
                    out.ok = false;
                    out.unsupported = true;
                    out.error = r.output.empty() ? "systemctl is not available here" : r.output;
                    out.failed_step = step;
                    return out;
                }
                if (r.exit_code != 0) {
                    out.ok = false;
                    out.needs_root = looks_like_permission(r);
                    out.error = r.output.empty()
                                    ? std::string("systemctl ") + verb + " failed"
                                    : r.output;
                    out.failed_step = step;
                    return out;
                }
                out.changed = true;
                out.did.push_back(step_name(step));
                break;
            }
            case Step::Nothing:
            default:
                break;
        }
    }

    return out;
}

Outcome reconcile_now(const Effects& fx, bool want_armed) {
    const Reading reading = observe(fx, want_armed);

    // Not knowing is not the same as knowing it is down, and acting on the
    // guess is how the panel would come to record a borrow it never made.
    // Refuse instead, and say why.
    if (!reading.nm_known) {
        Outcome out;
        out.ok = false;
        out.unsupported = true;
        out.error = reading.why;
        return out;
    }

    const Observed& o = reading.observed;
    const Plan plan = reconcile(o);

    if (!plan_is_safe(o, plan)) {
        // Should be unreachable: reconcile() is the only producer of plans and
        // its own suite proves every plan it makes is safe. Kept because the
        // cost of being wrong here is a device with no networking and nothing
        // recording why, and the cost of the check is one function call.
        Outcome out;
        out.ok = false;
        out.error = "refused an unsafe networking plan";
        return out;
    }

    return apply(fx, plan);
}

std::string custody_note(bool want_armed, const Outcome& outcome) {
    if (outcome.ok) {
        if (!outcome.changed) {
            return {};
        }
        return want_armed ? "NetworkManager paused while this gadget is up."
                          : "NetworkManager running again.";
    }
    // Short and in the operator's terms; the path and errno belong in a log.
    // A deploy that worked is never reported as failed over custody.
    switch (outcome.failed_step) {
        case Step::WriteMarker:
            // Nothing was stopped: the record comes first.
            return "Deployed. Wi-Fi left running, as it was.";
        case Step::StopNetworkManager:
            return "Deployed. NetworkManager could not be paused.";
        case Step::StartNetworkManager:
            // The one that matters: networking is DOWN and still owed back.
            return "Deployed, but NetworkManager did not restart.";
        case Step::ClearMarker:
            // It did start; only the stale record is left, and the next
            // reconcile clears it.
            return "NetworkManager running again.";
        case Step::Nothing:
        default:
            // The probe failed or the plan was refused: nothing was touched.
            return "Deployed. Networking left as it was.";
    }
}

} // namespace service::netcustody
