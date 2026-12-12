/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The remote panel's key queue (platform/screen_mirror.cpp), with the real
 * socket and the real pump() and a stand-in for the screen.
 *
 * The mirror says "the panel did not draw a frame in time" after 1.5 s, and
 * that has to mean a panel that is stuck, not one that is busy pressing keys.
 * Three things keep it so, each checked here:
 *
 *   - At most 16 keys are accepted and not yet pressed, counting the ones the
 *     LVGL thread has taken. When those did not count, a second 16 queued up
 *     behind the 16 being pressed.
 *   - One pass presses keys for about 100 ms and then lets the loop draw.
 *   - A frame waits for the keys sent before it, but for half a second at
 *     most; then it shows how far the panel has got.
 *
 * Found by test-hostile.sh: on a page that lays itself out again on every
 * key, a frame asked for after a key flood timed out.
 */

#include "../src/platform/keymap.h"
#include "../src/platform/screen_mirror.h"
#include "../src/platform/screenshot_service.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("    %-66s %s\n", what, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

// What stands in for the panel: every key pressed is counted, and a press can
// be made to wait, as a slow page makes it wait.
std::mutex mu;
std::condition_variable cv;
int pressed = 0;
std::vector<uint32_t> pressed_keys;
std::atomic<int> slow_ms{0};  // what every press costs, as a slow page costs it
int hold_at = -1;        // the press that waits (0 = the first), -1 = none
bool holding = false;    // a press is waiting right now
bool let_go = false;
std::atomic<bool> secret{false};
std::atomic<int> pressed_at_capture{-1};

void press(uint32_t key) {
    if (slow_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms.load()));
    }
    std::unique_lock<std::mutex> lk(mu);
    pressed_keys.push_back(key);
    if (pressed == hold_at) {
        holding = true;
        cv.notify_all();
        cv.wait(lk, [] { return let_go; });
        holding = false;
    }
    ++pressed;
}

void hold_the_press(int which) {
    std::lock_guard<std::mutex> lk(mu);
    hold_at = which;
    let_go = false;
}

void wait_until_held() {
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [] { return holding; });
}

void release() {
    {
        std::lock_guard<std::mutex> lk(mu);
        let_go = true;
        hold_at = -1;
    }
    cv.notify_all();
}

int presses() {
    std::lock_guard<std::mutex> lk(mu);
    return pressed;
}

std::string sock_path;

// One command, one connection, as the engine does it.
std::string ask(const std::string& line) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock_path.c_str());
    timeval tv{};
    tv.tv_sec = 5;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return "<no connection>";
    }
    const std::string out = line + "\n";
    (void)!::write(fd, out.data(), out.size());
    std::string reply;
    char buf[256];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n <= 0) {
            break;
        }
        reply.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fd);
    return reply;
}

const char* const kOk = "OK\n";
const char* const kBusy = "ERR dropped (ui busy)\n";

// Sends `count` keys and says how many were taken. The names go round, so the
// order they are pressed in can be told.
const char* const kNames[] = {"up", "down", "left", "right", "enter"};
std::vector<uint32_t> sent_keys;
int send_keys(int count) {
    int taken = 0;
    for (int i = 0; i < count; ++i) {
        const char* name = kNames[sent_keys.size() % 5];
        if (ask(std::string("KEY ") + name) == kOk) {
            sent_keys.push_back(platform::keymap::from_name(name));
            ++taken;
        }
    }
    return taken;
}

// The LVGL loop, for as long as it takes to press everything accepted.
void run_loop_until_pressed(int total) {
    for (int i = 0; i < 2000 && presses() < total; ++i) {
        platform::mirror::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace

// The screen, replaced: no LVGL here. The frame records how many keys had
// been pressed when it was taken.
namespace platform::screenshot {
bool capture_rgb(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height) {
    pressed_at_capture = presses();
    rgb.assign(12, 0x40);
    width = 2;
    height = 2;
    return true;
}
bool encode_png_rgb(const std::vector<uint8_t>& rgb, uint32_t, uint32_t, std::vector<uint8_t>& out) {
    out.assign(rgb.begin(), rgb.end());
    return true;
}
} // namespace platform::screenshot

int main() {
    char tmpl[] = "/tmp/p4mq.XXXXXX";
    const char* dir = ::mkdtemp(tmpl);
    if (!dir) {
        std::perror("mkdtemp");
        return 2;
    }
    sock_path = std::string(dir) + "/m.sock";
    ::setenv("P4WNP1_MIRROR_SOCKET", sock_path.c_str(), 1);
    if (!platform::mirror::start(press, [] { return secret.load(); })) {
        std::printf("    the mirror did not start\n");
        return 2;
    }

    std::printf("  the queue alone\n");
    check(send_keys(16) == 16, "16 keys are taken");
    check(ask("KEY down") == kBusy, "the 17th is dropped, and says the panel is busy");
    platform::mirror::pump();
    check(presses() == 16, "one pass presses all 16 when they are quick");
    check(send_keys(1) == 1, "and then there is room again");
    platform::mirror::pump();

    std::printf("  while the panel is pressing them\n");
    {
        const int before = presses();
        check(send_keys(16) == 16, "16 keys queued");
        hold_the_press(before);  // the first of them waits
        std::thread ui(platform::mirror::pump);
        wait_until_held();
        check(send_keys(16) == 0, "none of 16 more is taken while the first 16 are not pressed");
        release();
        ui.join();
        run_loop_until_pressed(before + 16);
        check(presses() == before + 16, "the 16 are pressed");
        check(send_keys(1) == 1, "and then there is room again");
        run_loop_until_pressed(before + 17);
    }
    {
        const int before = presses();
        check(send_keys(16) == 16, "16 keys queued again");
        hold_the_press(before + 10);  // ten pressed, the eleventh waits
        std::thread ui(platform::mirror::pump);
        wait_until_held();
        check(send_keys(16) == 10, "ten pressed so far: exactly ten more are taken");
        release();
        ui.join();
        run_loop_until_pressed(before + 26);
        check(presses() == before + 26, "all 26 are pressed in the end");
    }

    std::printf("  a frame asked for after quick keys\n");
    {
        const int before = presses();
        check(send_keys(5) == 5, "five keys, then SCREEN");
        std::string reply;
        std::thread viewer([&reply] { reply = ask("SCREEN"); });
        // The request is in once the socket thread is waiting on it; until
        // then a pass only presses keys.
        for (int i = 0; i < 400 && pressed_at_capture.load() < before + 5; ++i) {
            platform::mirror::pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        viewer.join();
        check(reply.rfind("OK 12\n", 0) == 0, "the frame arrives");
        check(pressed_at_capture.load() == before + 5, "and it was taken after all five");
    }

    std::printf("  keys that are slow, as on a page that redraws on each\n");
    {
        const int before = presses();
        slow_ms = 40;  // 16 of them: 640 ms, against 100 ms for one pass
        check(send_keys(16) == 16, "16 slow keys queued");
        platform::mirror::pump();
        const int first_pass = presses() - before;
        check(first_pass >= 1 && first_pass < 16, "one pass presses some and stops when its time is used");
        check(send_keys(16) == first_pass, "as many more are taken as were pressed, and no more");
        run_loop_until_pressed(before + 16 + first_pass);
        check(presses() == before + 16 + first_pass, "the later passes press the rest");
        bool in_order = false;
        {
            std::lock_guard<std::mutex> lk(mu);
            in_order = pressed_keys == sent_keys;
        }
        check(in_order, "every key accepted so far was pressed, in the order sent");
    }

    std::printf("  a frame asked for behind slow keys\n");
    {
        const int before = presses();
        slow_ms = 60;  // 16 of them: about a second
        check(send_keys(16) == 16, "16 slow keys, then SCREEN");
        std::string reply;
        std::atomic<bool> answered{false};
        const auto asked = std::chrono::steady_clock::now();
        std::chrono::steady_clock::duration took{};
        std::thread viewer([&] {
            reply = ask("SCREEN");
            took = std::chrono::steady_clock::now() - asked;
            answered = true;
        });
        for (int i = 0; i < 4000 && !answered; ++i) {
            platform::mirror::pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        viewer.join();
        const int at_capture = pressed_at_capture.load() - before;
        const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(took).count());
        std::printf("    (the frame came after %ld ms, with %d of the 16 pressed)\n", ms, at_capture);
        check(reply.rfind("OK 12\n", 0) == 0, "the frame arrives, not \"did not draw a frame in time\"");
        check(at_capture >= 1, "it waited for the first keys");
        check(at_capture < 16, "it did not wait for all 16");
        run_loop_until_pressed(before + 16);
        check(presses() == before + 16, "and the rest are still pressed afterwards");
        slow_ms = 0;
    }

    std::printf("  when the one-time password comes up\n");
    {
        const int before = presses();
        check(send_keys(16) == 16, "16 keys queued");
        secret = true;
        platform::mirror::pump();
        check(presses() == before, "none of them is pressed");
        check(ask("KEY down").rfind("NO ", 0) == 0, "a key is refused while it is up");
        std::string reply;
        std::atomic<bool> answered{false};
        std::thread viewer([&] {
            reply = ask("SCREEN");
            answered = true;
        });
        for (int i = 0; i < 400 && !answered; ++i) {
            platform::mirror::pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        viewer.join();
        check(reply.rfind("NO ", 0) == 0, "and so is the frame");
        secret = false;
        platform::mirror::pump();
        check(send_keys(17) == 16, "afterwards the queue is whole again: 16 of 17 taken");
        run_loop_until_pressed(before + 16);
        check(presses() == before + 16, "and those are pressed");
    }

    platform::mirror::stop();
    ::unlink(sock_path.c_str());
    ::rmdir(dir);
    if (failures) {
        std::printf("\n  %d FAILED\n", failures);
        return 1;
    }
    return 0;
}
