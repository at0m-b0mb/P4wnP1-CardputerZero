/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Is the thing at the end of this unix socket the engine?
 *
 * The engine runs as root and the panel does not, so the question has an
 * answer the panel can check for itself. The engine listens on a socket in a
 * directory it made: owned by root, writable by nobody else. No other account
 * can create, replace or remove a name in such a directory, so a socket found
 * there was put there by root. That is checked twice, by two things that do
 * not depend on each other:
 *
 *   before connecting   lstat on the socket, its directory and the directory
 *                       above: who owns them, and who else may write them.
 *                       Links are never followed.
 *   after connecting    the kernel's own word for who is on the other end
 *                       (SO_PEERCRED), before a byte is written.
 *
 * A TCP port offers neither: 127.0.0.1:8000 answers for whoever bound it, and
 * while the engine is down anyone can. See engine_endpoint.h for what the
 * panel does when no such socket is there.
 *
 * Nothing here sends anything, and nothing here knows about the engine's API.
 */

#pragma once

#include <string>
#include <sys/types.h>

namespace service {

struct SocketTrust {
    // The socket is there and only `owner` could have put it there.
    bool ok = false;
    // Something is at the path, trusted or not. False means "no engine here",
    // which is not the same as "something here that is not the engine".
    bool present = false;
    // When !ok: why, in words a screen can show.
    std::string why;
};

// The checks made before connecting. `owner` is who the engine runs as: 0.
SocketTrust verify_engine_socket(const std::string& path, uid_t owner);

// The uid of the process at the other end of a connected unix socket, as the
// kernel recorded it when that process started listening. False when the
// kernel will not say.
bool peer_uid(int fd, uid_t& uid);

// Connect to the socket at `path` and return the descriptor only if the peer
// is `owner`; -1 otherwise, with the reason in `why`. Nothing is written to
// the socket. The descriptor is non-blocking and close-on-exec. The connect
// itself never waits: a unix socket whose listener is not accepting says so
// at once.
//
// This does NOT repeat verify_engine_socket; call that first. The two are
// separate so that each can be tested, and switched off in a test, alone.
int connect_to_peer(const std::string& path, uid_t owner, std::string& why);

} // namespace service
