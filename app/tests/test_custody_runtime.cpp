/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The half of network custody that touches the machine, driven against a fake
 * runner and a marker in a temp directory. Nothing here needs root, systemd,
 * or a NetworkManager -- which is the point: the paths that matter are the
 * failure paths, and those are the ones you cannot arrange on a real device
 * on demand.
 */

#include "../src/service/network_custody_runtime.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace service::netcustody;

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-62s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

bool exists(const std::string& p) {
    struct stat st {};
    return stat(p.c_str(), &st) == 0;
}

std::string temp_marker() {
    static int n = 0;
    std::string dir = "/tmp/p4wnp1-custody-test-" + std::to_string(getpid()) +
                      "-" + std::to_string(n++);
    mkdir(dir.c_str(), 0755);
    return dir + "/marker";
}

// A runner that answers from a script and records what it was asked.
struct FakeSystemctl {
    bool nm_running = true;
    bool stop_fails_permission = false;
    bool start_fails = false;
    bool missing = false;            // systemctl not on this machine
    std::vector<std::string> calls;

    Runner runner() {
        return [this](const std::vector<std::string>& argv) {
            CommandResult r;
            std::string joined;
            for (const auto& a : argv) {
                joined += (joined.empty() ? "" : " ") + a;
            }
            calls.push_back(joined);

            if (missing) {
                r.ran = false;
                r.output = "command not found: systemctl";
                return r;
            }
            r.ran = true;

            if (argv.size() >= 2 && argv[1] == "is-active") {
                r.exit_code = nm_running ? 0 : 3;
                return r;
            }
            if (argv.size() >= 2 && argv[1] == "stop") {
                if (stop_fails_permission) {
                    r.exit_code = 1;
                    r.output = "Interactive authentication required.";
                    return r;
                }
                nm_running = false;
                r.exit_code = 0;
                return r;
            }
            if (argv.size() >= 2 && argv[1] == "start") {
                if (start_fails) {
                    r.exit_code = 1;
                    r.output = "Job for NetworkManager.service failed.";
                    return r;
                }
                nm_running = true;
                r.exit_code = 0;
                return r;
            }
            r.exit_code = 0;
            return r;
        };
    }
};

} // namespace

int main() {
    std::printf("Custody runtime\n\n  borrowing\n");
    {
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Outcome out = reconcile_now(fx, /*want_armed=*/true);
        check(out.ok, "arming succeeds");
        check(out.changed, "...and says something changed");
        check(exists(fx.marker_path), "the borrow is recorded on disk");
        check(!sys.nm_running, "NetworkManager is stopped");
        check(out.did.size() == 2, "two steps were taken");
        // The ordering IS the safety property.
        check(!out.did.empty() && out.did[0] == std::string("record that networking is borrowed"),
              "the record is written BEFORE the stop");
        std::remove(fx.marker_path.c_str());
    }
    {
        // Arming twice must not write a second marker or stop a stopped
        // service: reconcile is called on every arm, not only the first.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        reconcile_now(fx, true);
        sys.calls.clear();
        const Outcome again = reconcile_now(fx, true);
        check(again.ok, "arming again succeeds");
        check(!again.changed, "...and changes nothing the second time");
        std::remove(fx.marker_path.c_str());
    }

    std::printf("\n  giving it back\n");
    {
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        reconcile_now(fx, true);           // borrow
        const Outcome out = reconcile_now(fx, false);  // disarm
        check(out.ok, "disarming succeeds");
        check(sys.nm_running, "NetworkManager is running again");
        check(!exists(fx.marker_path), "the record is cleared");
        check(out.did.size() == 2 && out.did[0] == std::string("start NetworkManager"),
              "it is STARTED before the record is cleared");
    }
    {
        // The whole reason the marker exists: the process died while armed.
        // A fresh run, told nothing is armed, must still give networking back.
        FakeSystemctl sys;
        sys.nm_running = false;            // as the crash left it
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        { std::FILE* f = std::fopen(fx.marker_path.c_str(), "w"); std::fputs("x\n", f); std::fclose(f); }

        const Outcome out = reconcile_now(fx, /*want_armed=*/false);
        check(out.ok, "a crash recovery succeeds");
        check(sys.nm_running, "...and NetworkManager is back up");
        check(!exists(fx.marker_path), "...with the record cleared");
    }
    {
        // NetworkManager down, no marker: somebody else stopped it on purpose
        // and it is not ours to switch back on.
        FakeSystemctl sys;
        sys.nm_running = false;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Outcome out = reconcile_now(fx, false);
        check(out.ok, "a service we never borrowed is left alone");
        check(!out.changed, "...nothing happens at all");
        check(!sys.nm_running, "...and it stays down");
    }

    std::printf("\n  when it is not allowed to\n");
    {
        FakeSystemctl sys;
        sys.stop_fails_permission = true;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Outcome out = reconcile_now(fx, true);
        check(!out.ok, "a refused stop is reported as a failure");
        check(out.needs_root, "...named as a permissions problem, not a mystery");
        check(out.error.find("authentication") != std::string::npos,
              "...in the system's own words");
        // It recorded a borrow it did not manage to take. That is the SAFE
        // direction: the next reconcile starts a service that is already up,
        // which is harmless, and clears the record.
        check(exists(fx.marker_path), "the record was written first, as designed");

        const Outcome recover = reconcile_now(fx, false);
        check(recover.ok, "...and the next disarm cleans it up");
        check(!exists(fx.marker_path), "...leaving no record behind");
    }
    {
        // A start that fails must NOT clear the record: that is precisely the
        // state where the next run has to know it still owes a restore.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        reconcile_now(fx, true);
        sys.start_fails = true;

        const Outcome out = reconcile_now(fx, false);
        check(!out.ok, "a failed restore is reported as a failure");
        check(exists(fx.marker_path),
              "...and the record SURVIVES, so the debt is not forgotten");

        sys.start_fails = false;
        const Outcome retry = reconcile_now(fx, false);
        check(retry.ok && !exists(fx.marker_path), "...and a retry finishes the job");
    }
    {
        // No systemd at all, which is every non-Linux host this builds on.
        FakeSystemctl sys;
        sys.missing = true;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Outcome out = reconcile_now(fx, true);
        check(!out.ok, "a machine with no systemctl fails honestly");
        check(out.unsupported, "...flagged as unsupported rather than refused");
        std::remove(fx.marker_path.c_str());
    }

    std::printf("\n  dry run\n");
    {
        // What the first run on real hardware should do: say what it would do.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        fx.dry_run = true;

        const Outcome out = reconcile_now(fx, true);
        check(out.ok, "a dry run succeeds");
        check(!out.changed, "...and changes nothing");
        check(!exists(fx.marker_path), "...writes no marker");
        check(sys.nm_running, "...and leaves NetworkManager alone");
        check(out.did.size() == 2, "...while still reporting both steps");
        check(!out.did.empty() && out.did[0].rfind("would ", 0) == 0,
              "...each marked as hypothetical");
    }

    std::printf("\n  observing\n");
    {
        // A command that could not run must not read as "not running": that
        // would let a plan skip the stop and believe it had borrowed
        // networking it never took.
        FakeSystemctl sys;
        sys.missing = true;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Reading reading = observe(fx, true);
        check(!reading.nm_known, "an unrunnable probe is recorded as NOT KNOWN");
        check(!reading.why.empty(), "...with the reason it could not be read");

        // Why it still matters. A failed probe cannot be told apart from
        // "not running" once collapsed, and "not running" now plans NOTHING
        // on arm -- no record, which is right, but also no stop. If
        // NetworkManager is in fact up, a collapsed probe would leave it
        // fighting the gadget with the panel none the wiser. So the safe
        // behaviour is to refuse and say why, never to guess either way.
        Observed collapsed = reading.observed;
        collapsed.nm_running = false;
        const Plan guessed = reconcile(collapsed);
        check(!guessed.contains(Step::WriteMarker) && !guessed.contains(Step::StopNetworkManager),
              "...which collapsed would silently plan no stop at all");

        const Outcome out = reconcile_now(fx, true);
        check(!out.ok && out.unsupported, "...so reconcile_now refuses instead of guessing");
        check(!exists(fx.marker_path), "...and records nothing");
        check(out.failed_step == Step::Nothing, "...having started no step");
    }
    {
        // The case the planner change is for: NetworkManager down, not by us.
        // Arm, then disarm. It must still be down afterwards.
        FakeSystemctl sys;
        sys.nm_running = false;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();

        const Outcome arm = reconcile_now(fx, true);
        check(arm.ok && !arm.changed, "arming over a stopped NetworkManager changes nothing");
        check(!exists(fx.marker_path), "...and records no borrow");
        const Outcome disarm = reconcile_now(fx, false);
        check(disarm.ok && !disarm.changed, "...so disarming changes nothing either");
        check(!sys.nm_running, "...and a NetworkManager we never stopped stays stopped");
    }

    std::printf("\n  what the screen says\n");
    {
        Outcome ok_changed; ok_changed.ok = true; ok_changed.changed = true;
        check(custody_note(true, ok_changed) == "NetworkManager paused while this gadget is up.",
              "a borrow is said as a pause");
        check(custody_note(false, ok_changed) == "NetworkManager running again.",
              "a hand-back is said as running again");
        Outcome ok_quiet; ok_quiet.ok = true;
        check(custody_note(true, ok_quiet).empty(), "nothing done, nothing said");

        // Driven through the real apply(), so the failed step is the one the
        // runtime records, not one the test made up.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        reconcile_now(fx, true);
        sys.start_fails = true;
        const Outcome failed_start = reconcile_now(fx, false);
        check(failed_start.failed_step == Step::StartNetworkManager, "a failed start is recorded as such");
        check(custody_note(false, failed_start).find("did not restart") != std::string::npos,
              "...and says networking did NOT come back");
        check(custody_note(false, failed_start).find("left running") == std::string::npos,
              "...never that Wi-Fi was left running");
        std::remove(fx.marker_path.c_str());

        FakeSystemctl refused;
        refused.stop_fails_permission = true;
        Effects fx2;
        fx2.run = refused.runner();
        fx2.marker_path = temp_marker();
        const Outcome failed_stop = reconcile_now(fx2, true);
        check(failed_stop.failed_step == Step::StopNetworkManager, "a refused stop is recorded as such");
        check(custody_note(true, failed_stop).find("could not be paused") != std::string::npos,
              "...and says the pause did not happen");
        std::remove(fx2.marker_path.c_str());

        Outcome unknown; unknown.ok = false; unknown.unsupported = true;
        check(custody_note(true, unknown) == "Deployed. Networking left as it was.",
              "a refused probe says nothing was touched");
    }
    {
        // systemctl is never allowed to prompt.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        reconcile_now(fx, true);
        bool asked_quietly = false;
        for (const auto& c : sys.calls) {
            if (c.find("systemctl stop") == 0) {
                asked_quietly = c.find("--no-ask-password") != std::string::npos;
            }
        }
        check(asked_quietly, "stop is sent with --no-ask-password");
        std::remove(fx.marker_path.c_str());
    }

    std::printf("\n  the record is never written through a link\n");
    {
        // The record's directory is writable by the whole sudo group, so the
        // name can be a link someone else planted. Writing through it would
        // truncate their target with this user's rights.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        const std::string victim = fx.marker_path + "-victim";
        { std::FILE* f = std::fopen(victim.c_str(), "w"); std::fputs("precious\n", f); std::fclose(f); }
        check(symlink(victim.c_str(), fx.marker_path.c_str()) == 0, "(a link is planted where the record goes)");

        const Outcome out = reconcile_now(fx, /*want_armed=*/true);
        char buf[32] = {0};
        { std::FILE* f = std::fopen(victim.c_str(), "r"); if (f) { if (!std::fgets(buf, sizeof(buf), f)) buf[0] = 0; std::fclose(f); } }
        check(std::string(buf) == "precious\n", "the file the link pointed at is untouched");
        struct stat st {};
        check(out.ok && lstat(fx.marker_path.c_str(), &st) == 0 && S_ISREG(st.st_mode),
              "the record is written as a real file in its place");
        check(!sys.nm_running, "...and the borrow went ahead");
        std::remove(fx.marker_path.c_str());
        std::remove(victim.c_str());
    }
    {
        // The same with a link to a file that does not exist yet: the old
        // code created it, at a path of the planter's choosing.
        FakeSystemctl sys;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        const std::string target = fx.marker_path + "-not-there";
        check(symlink(target.c_str(), fx.marker_path.c_str()) == 0, "(a dangling link is planted)");
        const Outcome out = reconcile_now(fx, /*want_armed=*/true);
        check(out.ok && !exists(target), "nothing is created where the link pointed");
        struct stat st {};
        check(lstat(fx.marker_path.c_str(), &st) == 0 && S_ISREG(st.st_mode), "the record replaces the link");
        const Outcome back = reconcile_now(fx, /*want_armed=*/false);
        check(back.ok && sys.nm_running && lstat(fx.marker_path.c_str(), &st) != 0,
              "...and is cleared again when networking is handed back");
    }
    {
        // A link alone is not a record: it must not make the panel believe it
        // owes NetworkManager back.
        FakeSystemctl sys;
        sys.nm_running = false;
        Effects fx;
        fx.run = sys.runner();
        fx.marker_path = temp_marker();
        const std::string victim = fx.marker_path + "-victim";
        { std::FILE* f = std::fopen(victim.c_str(), "w"); std::fputs("x\n", f); std::fclose(f); }
        check(symlink(victim.c_str(), fx.marker_path.c_str()) == 0, "(a link to a real file, NetworkManager down)");
        const Outcome out = reconcile_now(fx, /*want_armed=*/false);
        check(out.ok && !out.changed && !sys.nm_running, "a planted link does not count as a borrow we made");
        std::remove(fx.marker_path.c_str());
        std::remove(victim.c_str());
    }

#if defined(__linux__)
    std::printf("\n  the real runner (Linux only)\n");
    {
        const Effects real = system_effects();
        const CommandResult t = real.run({"true"});
        check(t.ran && t.exit_code == 0, "a command that succeeds reads as success");
        const CommandResult f = real.run({"sh", "-c", "echo out; echo err >&2; exit 3"});
        check(f.ran && f.exit_code == 3, "an exit code comes back as given");
        check(f.output == "out\nerr", "...with stdout and stderr both captured");
        const CommandResult m = real.run({"p4wnp1-no-such-command"});
        check(!m.ran, "a command that does not exist did not run");
        // Nothing of ours leaks into the child: fd 3 and up are closed.
        const CommandResult fdl = real.run({"sh", "-c", "ls /proc/self/fd | wc -l"});
        check(fdl.ran && fdl.exit_code == 0 && std::atoi(fdl.output.c_str()) <= 4,
              "the child inherits only stdin, stdout and stderr");
    }
#endif

    std::printf("\n%s\n",
                failures == 0 ? "ALL CUSTODY RUNTIME CHECKS PASS" : "CUSTODY RUNTIME FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
