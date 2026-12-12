/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "child_proc.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace service {
namespace {

constexpr size_t kMaxCaptured = 256 * 1024;   // a long apt log must not eat the board's RAM
// One line of output still waiting for its newline. Nothing the helper prints
// is near this; without a limit a stream with no newline in it grew the
// buffer until the board ran out of memory.
constexpr size_t kMaxPendingLine = 8 * 1024;
// What one poll() reads from one pipe before it returns to the caller.
constexpr size_t kMaxReadPerPoll = 64 * 1024;

// A pipe whose ends do not leak into other children: without O_CLOEXEC every
// later fork (dpkg-query, the hotspot helpers) inherited the installer's pipes.
int make_pipe(int fds[2]) {
#ifdef __linux__
    return pipe2(fds, O_CLOEXEC);
#else
    if (pipe(fds) != 0) return -1;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}

bool set_nonblock(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void close_fd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

void wipe(std::string& s) {
    // The whole buffer, not just size(): a string that once held more keeps
    // the old bytes past its end. The capacity is kept on purpose -- giving
    // it back (shrink_to_fit) made the next password grow through a series
    // of freed, unwiped buffers. Callers reserve once and stay inside it.
    const size_t cap = s.capacity();
    s.resize(cap);
    volatile char* p = cap ? &s[0] : nullptr;
    for (size_t i = 0; p && i < cap; ++i) {
        p[i] = '\0';
    }
    s.clear();
}

Proc::~Proc() {
    if (pid_ > 0) {
        terminate();
        reap(false);
    }
    close_fd(out_);
    close_fd(err_fd_);
}

bool Proc::start(const std::vector<std::string>& argv, std::string* secret, std::string& error) {
    if (argv.empty() || pid_ > 0) {
        error = "nothing to start";
        return false;
    }
    int in_pipe[2], out_pipe[2], err_pipe[2];
    if (make_pipe(in_pipe) != 0) {
        error = std::strerror(errno);
        return false;
    }
    if (make_pipe(out_pipe) != 0) {
        error = std::strerror(errno);
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        return false;
    }
    if (make_pipe(err_pipe) != 0) {
        error = std::strerror(errno);
        for (int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1]}) ::close(fd);
        return false;
    }

    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) {
        args.push_back(const_cast<char*>(a.c_str()));
    }
    args.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        error = std::strerror(errno);
        for (int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) ::close(fd);
        return false;
    }
    if (pid == 0) {
        // Its own process group, so a stop reaches the whole tree it starts.
        setpgid(0, 0);
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        for (int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) ::close(fd);
#ifdef __linux__
        // Nothing but stdin/out/err reaches the child: not the mirror socket,
        // not a connection to it, not another child's pipe.
        close_range(3, ~0U, 0);
#endif
        execvp(args[0], args.data());
        const char msg[] = "could not start the program\n";
        (void)!::write(STDERR_FILENO, msg, sizeof(msg) - 1);
        _exit(127);
    }

    ::close(in_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[1]);
    pid_ = pid;
    out_ = out_pipe[0];
    err_fd_ = err_pipe[0];
    set_nonblock(out_);
    set_nonblock(err_fd_);

    if (secret) {
        // A password is a few dozen bytes; a pipe holds 64 KB, so this cannot
        // block. Written in two parts so no second copy of it is made. A child
        // that already exited makes write() fail with EPIPE; main() catches
        // SIGPIPE with a no-op, so that ends the write, not the panel.
        auto put = [&](const char* p, size_t left) {
            while (left > 0) {
                const ssize_t n = ::write(in_pipe[1], p, left);
                if (n <= 0) {
                    return false;
                }
                p += n;
                left -= static_cast<size_t>(n);
            }
            return true;
        };
        if (put(secret->data(), secret->size())) {
            put("\n", 1);
        }
        wipe(*secret);
    }
    ::close(in_pipe[1]);
    return true;
}

// Hand over every complete line in buf, and keep what is left for the next
// read. A line is at most kMaxPendingLine: a longer one is handed over cut,
// once, and the rest of it is thrown away up to its newline, however many
// reads that takes.
void Proc::split_lines(std::string& buf, const std::function<void(const std::string&)>& on_line) {
    size_t start = 0;
    for (;;) {
        const size_t nl = buf.find('\n', start);
        if (nl == std::string::npos) {
            break;
        }
        if (out_skipping_) {
            out_skipping_ = false;   // the tail of a line already handed over
        } else {
            std::string line = buf.substr(start, std::min(nl - start, kMaxPendingLine));
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            on_line(line);
        }
        start = nl + 1;
    }
    buf.erase(0, start);
    if (out_skipping_) {
        buf.clear();
    } else if (buf.size() > kMaxPendingLine) {
        on_line(buf.substr(0, kMaxPendingLine));
        buf.clear();
        out_skipping_ = true;
    }
}

void Proc::drain(int& fd, std::string& buf, bool is_stdout,
                 const std::function<void(const std::string&)>& on_line) {
    if (fd < 0) {
        return;
    }
    char chunk[4096];
    // poll() is called from the screen's own timer, so it has to come back.
    // Reading until the pipe is empty does not, when the child writes as fast
    // as this reads: the loop never sees an empty pipe and the screen never
    // draws again. So one call takes a fixed amount and leaves the rest for
    // the next; a child that is that far ahead simply waits on a full pipe.
    size_t budget = kMaxReadPerPoll;
    for (;;) {
        if (budget == 0) {
            break;
        }
        const ssize_t n = ::read(fd, chunk, std::min(sizeof(chunk), budget));
        if (n > 0) {
            budget -= static_cast<size_t>(n);
            buf.append(chunk, static_cast<size_t>(n));
            // Bounded after every read, not once at the end: a child that
            // writes faster than this loop reads would otherwise grow the
            // buffer for as long as it kept writing.
            if (is_stdout) {
                if (all_out_.size() < kMaxCaptured) {
                    all_out_.append(chunk, static_cast<size_t>(n));
                }
                split_lines(buf, on_line);
            } else if (buf.size() > 32 * 1024) {
                buf.erase(0, buf.size() - 16 * 1024);
            }
            continue;
        }
        if (n == 0) {
            close_fd(fd);
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            close_fd(fd);
        }
        break;
    }
    if (!is_stdout) {
        if (buf.size() > 16 * 1024) {
            buf.erase(0, buf.size() - 16 * 1024);
        }
        return;
    }
    if (fd < 0 && !buf.empty()) {
        if (!out_skipping_) {
            on_line(buf);   // a last line without a newline
        }
        buf.clear();
    }
}

void Proc::reap(bool block) {
    if (pid_ <= 0) {
        return;
    }
    int status = 0;
    const pid_t r = waitpid(pid_, &status, block ? 0 : WNOHANG);
    if (r == pid_) {
        exit_code_ = WIFEXITED(status) ? WEXITSTATUS(status)
                                       : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1);
        pid_ = -1;
    }
}

bool Proc::poll(const std::function<void(const std::string&)>& on_line) {
    if (finished_) {
        return false;
    }
    drain(out_, out_buf_, true, on_line);
    drain(err_fd_, err_, false, on_line);
    reap(false);
    if (pid_ <= 0 && out_ < 0 && err_fd_ < 0) {
        finished_ = true;
        return false;
    }
    if (pid_ <= 0) {
        // Exited, pipes still open: a grandchild may hold them. Read what is
        // there and stop waiting rather than hang on someone else's process.
        drain(out_, out_buf_, true, on_line);
        drain(err_fd_, err_, false, on_line);
        close_fd(out_);
        close_fd(err_fd_);
        finished_ = true;
        return false;
    }
    return true;
}

void Proc::terminate() {
    if (pid_ > 0) {
        // The child leads its own group (setpgid above). The group signal may
        // be refused for members running as root; sudo itself, whose real uid
        // is ours, accepts it and relays SIGTERM to its child.
        ::kill(-pid_, SIGTERM);
        ::kill(pid_, SIGTERM);
    }
}

void Proc::kill_hard() {
    if (pid_ > 0) {
        ::kill(-pid_, SIGKILL);
        ::kill(pid_, SIGKILL);
    }
}

} // namespace service
