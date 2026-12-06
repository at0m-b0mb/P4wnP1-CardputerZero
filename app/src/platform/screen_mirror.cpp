/*
 * SPDX-License-Identifier: MIT
 */

#include "screen_mirror.h"
#include "dev_env.h"

#include "keymap.h"
#include "screenshot_service.h"

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace platform::mirror {
namespace {

// Everything the socket thread and the LVGL thread share, under one lock.
struct Shared {
    std::mutex mu;
    std::condition_variable cv;
    uint64_t asked = 0;    // SCREEN requests made
    uint64_t served = 0;   // requests the LVGL thread has answered
    bool withheld = false;
    bool secret_now = false;  // refreshed every pump(), read by the socket thread
    bool captured = false;
    std::vector<uint8_t> rgb;
    uint32_t width = 0, height = 0;
    std::deque<uint32_t> keys;
};

Shared g;
InjectFn g_inject;
SecretFn g_secret;
int g_listen_fd = -1;
std::thread g_thread;
std::string g_path;
ino_t g_inode = 0;  // the socket we bound, so stop() never removes a successor's

// Never let a press storm (a held key in a browser) queue up minutes of input.
constexpr std::size_t kMaxQueuedKeys = 16;
// The LVGL loop runs every ~5 ms; a frame not served in this long means the UI
// is wedged, and the engine's own dial deadline is 2 s.
constexpr auto kFrameWait = std::chrono::milliseconds(1500);

void log_line(const char* fmt, const std::string& a) {
    std::fprintf(stderr, "[mirror] ");
    std::fprintf(stderr, fmt, a.c_str());
    std::fprintf(stderr, "\n");
}

bool send_all(int fd, const void* data, std::size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (len > 0) {
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, p, len, 0);
#endif
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        p += n;
        len -= static_cast<std::size_t>(n);
    }
    return true;
}

bool send_str(int fd, const std::string& s) {
    return send_all(fd, s.data(), s.size());
}

bool send_payload(int fd, const std::vector<uint8_t>& body) {
    return send_str(fd, "OK " + std::to_string(body.size()) + "\n") &&
           send_all(fd, body.data(), body.size());
}

// One line, at most 128 bytes: the protocol has nothing longer.
bool read_line(int fd, std::string& line) {
    line.clear();
    char c = 0;
    while (line.size() < 128) {
        const ssize_t n = ::recv(fd, &c, 1, 0);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        if (c == '\n') {
            return true;
        }
        line.push_back(c);
    }
    return false;
}

void answer_screen(int fd) {
    std::unique_lock<std::mutex> lk(g.mu);
    const uint64_t mine = ++g.asked;
    if (!g.cv.wait_for(lk, kFrameWait, [&] { return g.served >= mine; })) {
        lk.unlock();
        send_str(fd, "ERR the panel did not draw a frame in time\n");
        return;
    }
    if (g.withheld) {
        lk.unlock();
        send_str(fd, "NO the first-run walkthrough is showing the admin password\n");
        return;
    }
    if (!g.captured) {
        lk.unlock();
        send_str(fd, "ERR the screen could not be read\n");
        return;
    }
    // Copy out and encode with the lock released: encoding is the slow part,
    // and the LVGL thread must never wait on it.
    std::vector<uint8_t> rgb = g.rgb;
    const uint32_t w = g.width, h = g.height;
    lk.unlock();
    std::vector<uint8_t> png;
    if (!screenshot::encode_png_rgb(rgb, w, h, png)) {
        send_str(fd, "ERR the frame could not be encoded\n");
        return;
    }
    send_payload(fd, png);
}

void answer_key(int fd, const std::string& name) {
    const uint32_t code = keymap::from_name(name);
    if (code == 0) {
        send_str(fd, "ERR no such key\n");
        return;
    }
    // Decided under the lock, answered after it: send() can block for up to
    // the 2 s send timeout on a slow reader, and pump() on the LVGL thread
    // takes this same lock every pass.
    const char* reply = "OK\n";
    {
        std::lock_guard<std::mutex> lk(g.mu);
        // Blind keys are refused too, not just the picture. Stepping through
        // the walkthrough unseen would ACKNOWLEDGE the password, and the
        // device would erase it before anyone had read it.
        if (g.secret_now) {
            reply = "NO the first-run walkthrough is showing the admin password\n";
        } else if (g.keys.size() >= kMaxQueuedKeys) {
            reply = "ERR dropped (ui busy)\n";
        } else {
            g.keys.push_back(code);
        }
    }
    send_str(fd, reply);
}

void answer_info(int fd) {
    uint32_t w = 0, h = 0;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        w = g.width;
        h = g.height;
    }
    // Until the first frame the size is the panel's known one.
    if (w == 0 || h == 0) {
        w = 320;
        h = 170;
    }
    const std::string json = "{\"kind\":\"lcd\",\"width\":" + std::to_string(w) +
                             ",\"height\":" + std::to_string(h) + "}";
    send_payload(fd, std::vector<uint8_t>(json.begin(), json.end()));
}

void handle(int fd) {
    timeval tv{};
    tv.tv_sec = 2;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    std::string line;
    if (!read_line(fd, line)) {
        return;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    if (line == "SCREEN") {
        answer_screen(fd);
    } else if (line.rfind("KEY ", 0) == 0) {
        answer_key(fd, line.substr(4));
    } else if (line == "INFO") {
        answer_info(fd);
    } else {
        send_str(fd, "ERR unknown command\n");
    }
}

void serve(int listen_fd) {
    for (;;) {
        const int fd = ::accept(listen_fd, nullptr, nullptr);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;  // listener closed by stop()
        }
        // One at a time. The only client is the engine, and serialising is
        // what keeps a frame request from racing a key it just sent. A key
        // can therefore queue behind a SCREEN, but that waits the full
        // kFrameWait only when the UI thread is wedged -- normally one ~5 ms
        // loop pass -- and a key sent then could not be acted on anyway.
        handle(fd);
        ::close(fd);
    }
}

bool make_private_dir(const std::string& dir) {
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        return false;
    }
    struct stat st {};
    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid()) {
        return false;  // someone else's directory, or a symlink: do not use it
    }
    ::chmod(dir.c_str(), 0700);
    return true;
}

} // namespace

std::string socket_path() {
    if (const char* p = dev_getenv("P4WNP1_MIRROR_SOCKET"); p && p[0]) {
        return p;
    }
    std::string base;
    if (const char* x = std::getenv("XDG_RUNTIME_DIR"); x && x[0]) {
        base = x;
    } else {
        base = "/run/user/" + std::to_string(::getuid());
    }
    return base + "/p4wnp1_panel/mirror.sock";
}

bool start(InjectFn inject, SecretFn secret) {
    if (g_listen_fd >= 0) {
        return true;
    }
    g_inject = std::move(inject);
    g_secret = std::move(secret);
    g_path = socket_path();

    const auto slash = g_path.rfind('/');
    if (slash == std::string::npos || slash == 0) {
        log_line("bad socket path %s", g_path);
        return false;
    }
    if (!dev_getenv("P4WNP1_MIRROR_SOCKET") && !make_private_dir(g_path.substr(0, slash))) {
        log_line("cannot make a private directory for %s; remote panel off", g_path);
        return false;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (g_path.size() >= sizeof(addr.sun_path)) {
        log_line("socket path too long: %s", g_path);
        return false;
    }
    std::memcpy(addr.sun_path, g_path.c_str(), g_path.size() + 1);

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        log_line("socket() failed for %s", g_path);
        return false;
    }
    ::unlink(g_path.c_str());  // a socket left by a killed panel
    // 0600 from the start, not after: umask the bind so there is no window in
    // which another local user could connect.
    const mode_t old = ::umask(0177);
    const int rc = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    ::umask(old);
    if (rc != 0 || ::listen(fd, 4) != 0) {
        log_line("cannot listen on %s; remote panel off", g_path);
        ::close(fd);
        return false;
    }
    g_listen_fd = fd;
    struct stat st {};
    if (::lstat(g_path.c_str(), &st) == 0) {
        g_inode = st.st_ino;
    }
    g_thread = std::thread(serve, fd);
    log_line("remote panel listening on %s", g_path);
    return true;
}

void pump() {
    bool want_frame = false;
    std::deque<uint32_t> keys;
    const bool secret = g_secret && g_secret();
    {
        std::lock_guard<std::mutex> lk(g.mu);
        g.secret_now = secret;
        want_frame = g.asked > g.served;
        keys.swap(g.keys);
    }
    if (secret) {
        keys.clear();  // queued just before the walkthrough appeared: drop
    }
    // Keys first, so a frame asked for right after a key shows its effect.
    // The secret check runs again before EVERY key, not once per batch: one
    // key can open the walkthrough (closing the engine card does), and the
    // rest of a burst would then have pressed through the password unseen.
    for (uint32_t k : keys) {
        if (g_secret && g_secret()) {
            break;
        }
        if (g_inject) {
            g_inject(k);
        }
    }
    // A frame asked for alongside a key waits one pass of lv_timer_handler:
    // a page change redraws its title at once but its body on the next timer
    // tick, and the first capture showed the new title over the old page.
    if (!want_frame || !keys.empty()) {
        return;
    }
    std::vector<uint8_t> rgb;
    uint32_t w = 0, h = 0;
    const bool ok = !secret && screenshot::capture_rgb(rgb, w, h);
    {
        std::lock_guard<std::mutex> lk(g.mu);
        g.withheld = secret;
        g.captured = ok;
        if (ok) {
            g.rgb.swap(rgb);
            g.width = w;
            g.height = h;
        } else {
            g.rgb.clear();  // never serve a stale frame from before a secret
        }
        g.served = g.asked;
    }
    g.cv.notify_all();
}

void stop() {
    if (g_listen_fd < 0) {
        return;
    }
    ::shutdown(g_listen_fd, SHUT_RDWR);
    ::close(g_listen_fd);
    g_listen_fd = -1;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        g.served = g.asked;  // release any waiter
        g.captured = false;
    }
    g.cv.notify_all();
    // Detached, not joined: on Linux shutdown() wakes the accept(), but not
    // on every platform the desktop simulator runs on, and this runs only as
    // the process exits.
    if (g_thread.joinable()) {
        g_thread.detach();
    }
    // Only if it is still ours: a panel started while this one was exiting has
    // already bound a new socket at the same path.
    struct stat st {};
    if (::lstat(g_path.c_str(), &st) == 0 && st.st_ino == g_inode) {
        ::unlink(g_path.c_str());
    }
}

} // namespace platform::mirror
