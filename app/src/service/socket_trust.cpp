/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "socket_trust.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace service {
namespace {

std::string parent_of(const std::string& path) {
    const auto slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return {};
    }
    return slash == 0 ? "/" : path.substr(0, slash);
}

bool others_may_write(const struct stat& st) {
    return (st.st_mode & (S_IWGRP | S_IWOTH)) != 0;
}

SocketTrust refuse(bool present, const char* why) {
    SocketTrust t;
    t.present = present;
    t.why = why;
    return t;
}

} // namespace

SocketTrust verify_engine_socket(const std::string& path, uid_t owner) {
    // sun_path is a fixed array (108 bytes on Linux, 104 on macOS): a longer
    // path cannot be connected to, and must not be silently cut short into
    // a different one.
    struct sockaddr_un probe;
    if (path.empty() || path.front() != '/') {
        return refuse(false, "the engine socket path is not absolute");
    }
    if (path.size() >= sizeof(probe.sun_path) || path.find('\0') != std::string::npos) {
        return refuse(false, "the engine socket path is too long");
    }
    const std::string dir = parent_of(path);
    const std::string above = parent_of(dir);
    if (dir.empty() || dir == "/" || above.empty()) {
        // A socket directly in / has no directory of its own to vouch for it.
        return refuse(false, "the engine socket has no directory of its own");
    }

    // lstat throughout: a link is judged as a link, never as what it points
    // at. A directory that is a link is not a directory here.
    struct stat sock;
    if (::lstat(path.c_str(), &sock) != 0) {
        return refuse(false, "no engine socket");
    }

    // The directory above. If someone else could write it they could not make
    // a root-owned directory of their own, but they could swap in a different
    // one that root made for something else. One lstat closes that.
    struct stat up;
    if (::lstat(above.c_str(), &up) != 0 || !S_ISDIR(up.st_mode)) {
        return refuse(true, "the engine socket's folder is not in a real folder");
    }
    if ((up.st_uid != 0 && up.st_uid != owner) || others_may_write(up)) {
        return refuse(true, "others can replace the engine socket's folder");
    }

    struct stat d;
    if (::lstat(dir.c_str(), &d) != 0 || !S_ISDIR(d.st_mode)) {
        return refuse(true, "the engine socket's folder is not a real folder");
    }
    if (d.st_uid != owner) {
        return refuse(true, "the engine socket's folder is not the engine's");
    }
    if (others_may_write(d)) {
        return refuse(true, "others can write the engine socket's folder");
    }

    if (!S_ISSOCK(sock.st_mode)) {
        return refuse(true, "the engine socket is not a socket");
    }
    if (sock.st_uid != owner) {
        return refuse(true, "the engine socket is not the engine's");
    }

    SocketTrust t;
    t.ok = true;
    t.present = true;
    return t;
}

bool peer_uid(int fd, uid_t& uid) {
#if defined(__linux__)
    struct ucred cred;
    socklen_t len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof(cred)) {
        return false;
    }
    uid = cred.uid;
    return true;
#else
    // The simulator and the host tests (macOS, BSD).
    gid_t gid = 0;
    return ::getpeereid(fd, &uid, &gid) == 0;
#endif
}

int connect_to_peer(const std::string& path, uid_t owner, std::string& why) {
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(addr.sun_path)) {
        why = "the engine socket path is too long";
        return -1;
    }
    std::memcpy(addr.sun_path, path.c_str(), path.size());

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        why = "no socket to reach the engine with";
        return -1;
    }
    // Close-on-exec: the panel starts child processes (the installer, systemctl)
    // and none of them should inherit a line to the engine. Non-blocking: the
    // caller runs on the thread that reads the keyboard.
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        // ECONNREFUSED: a socket file nobody listens on -- the engine was
        // killed and has not restarted. EAGAIN: its queue is full.
        why = errno == EAGAIN ? "the engine is not accepting connections" : "the engine is not listening";
        ::close(fd);
        return -1;
    }

    uid_t peer = static_cast<uid_t>(-1);
    if (!peer_uid(fd, peer)) {
        why = "the system would not say who answered the engine socket";
        ::close(fd);
        return -1;
    }
    if (peer != owner) {
        why = "the engine socket was answered by another account";
        ::close(fd);
        return -1;
    }
    return fd;
}

} // namespace service
