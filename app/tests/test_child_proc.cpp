/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The process the engine installer runs: sudo, with the owner's password on
 * its stdin. What is pinned here is what happens to that password, and that
 * nothing the child prints can grow without limit.
 */

#include "../src/service/child_proc.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-62s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

// Poll to the end, collecting lines; gives up after ~10 s.
std::vector<std::string> run_out(service::Proc& proc) {
    std::vector<std::string> lines;
    for (int i = 0; i < 2000; ++i) {
        if (!proc.poll([&](const std::string& l) { lines.push_back(l); })) {
            break;
        }
        usleep(5000);
    }
    return lines;
}

bool all_zero(const char* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (p[i] != '\0') {
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
    std::printf("Child process\n\n  the password handed to the child\n");
    {
        // Not a real credential: a made-up string for this test.
        std::string secret;
        secret.reserve(129);
        secret = "made-up-pass phrase 77";
        const std::string expected = secret;
        const char* where = secret.data();
        const std::size_t room = secret.capacity();

        service::Proc proc;
        std::string error;
        check(proc.start({"/bin/cat"}, &secret, error), "the child starts");
        check(secret.empty(), "the caller's copy is emptied");
        // The string kept its buffer (wipe keeps the capacity on purpose), so
        // the bytes that held the password can be looked at directly.
        check(secret.data() == where && secret.capacity() == room, "(same buffer, as wipe promises)");
        check(all_zero(where, room), "...and every byte it occupied is zero");

        const std::vector<std::string> lines = run_out(proc);
        check(lines.size() == 1 && lines[0] == expected, "the child received exactly the password and a newline");
        check(proc.finished() && proc.exit_code() == 0, "...then end of input, and exited");
    }
    {
        // A buffer that once held something longer keeps those bytes past
        // size(): wipe has to clear the capacity, not the length.
        std::string s = "a much longer earlier value, 40 chars ...";
        const std::size_t room = s.capacity();
        s = "short";
        const char* where = s.data();
        service::wipe(s);
        check(s.empty() && all_zero(where, room), "wipe clears the whole buffer, not just the current length");
    }
    {
        // A child that exits without reading: the write fails (EPIPE), the
        // panel does not die, and the password is wiped all the same.
        std::string secret;
        secret.reserve(129);
        secret = "another made-up one";
        const char* where = secret.data();
        const std::size_t room = secret.capacity();
        service::Proc proc;
        std::string error;
        check(proc.start({"/usr/bin/true"}, &secret, error), "a child that never reads still starts");
        check(secret.empty() && all_zero(where, room), "...and the password is wiped even though nobody took it");
        run_out(proc);
        check(proc.finished(), "...and it is reaped");
    }

    std::printf("\n  what the child prints is bounded\n");
    {
        // Two megabytes with no newline in it grew the pending-line buffer
        // without limit, and the line it finally made froze the screen.
        service::Proc proc;
        std::string error;
        check(proc.start({"/bin/sh", "-c", "head -c 2000000 /dev/zero | tr '\\0' x; echo; echo 'P4 done 1'"}, nullptr, error),
              "a child with one enormous line starts");
        const std::vector<std::string> lines = run_out(proc);
        std::size_t longest = 0;
        for (const auto& l : lines) {
            longest = l.size() > longest ? l.size() : longest;
        }
        check(proc.finished(), "it runs to the end");
        check(longest <= 8 * 1024, "no line handed to the panel is longer than 8 KB");
        check(!lines.empty() && lines.back() == "P4 done 1", "...and the line after the flood still arrives whole");
        check(proc.stdout_text().size() <= 256 * 1024 + 4096, "the kept copy of its output is capped too");
    }
    {
        // A child that never stops and never pauses. poll() runs on the
        // screen's timer: reading "until the pipe is empty" never came back
        // from this one, and the panel froze with the installer card up.
        service::Proc proc;
        std::string error;
        check(proc.start({"/bin/sh", "-c", "exec yes 'P4 step 3 9 Unpacking the engine'"}, nullptr, error),
              "a child that prints without end starts");
        usleep(300 * 1000);   // let it fill the pipe
        std::size_t most = 0;
        bool still_running = true;
        const auto began = std::chrono::steady_clock::now();
        for (int i = 0; i < 20 && still_running; ++i) {
            std::size_t bytes = 0;
            still_running = proc.poll([&](const std::string& l) { bytes += l.size() + 1; });
            most = bytes > most ? bytes : most;
        }
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - began).count();
        check(still_running, "twenty polls all come back while it is still printing");
        check(most > 0 && most <= 64 * 1024 + 8 * 1024, "...each having read at most its 64 KB share");
        check(took < 5000, "...and in well under a second each");
        proc.terminate();
        bool gone = false;
        for (int i = 0; i < 1000 && !gone; ++i) {
            gone = !proc.poll([](const std::string&) {});
            usleep(2000);
        }
        check(gone && proc.finished(), "and it can still be stopped");
    }
    {
        service::Proc proc;
        std::string error;
        check(!proc.start({}, nullptr, error), "nothing to start is refused");
        service::Proc missing;
        check(missing.start({"/nonexistent/program"}, nullptr, error), "a program that is not there still forks");
        run_out(missing);
        check(missing.finished() && missing.exit_code() == 127, "...and reports 127, as a shell would");
    }

    std::printf("\n%s\n", failures == 0 ? "ALL CHILD PROCESS CHECKS PASS" : "CHILD PROCESS FAILURES PRESENT");
    return failures == 0 ? 0 : 1;
}
