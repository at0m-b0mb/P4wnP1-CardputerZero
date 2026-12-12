/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Where the engine is, and whether to believe it. The one place that decides.
 *
 * The rule, made afresh for every call (it costs three lstat calls):
 *
 *   1. The engine's unix socket is there and passes socket_trust.h
 *        -> talk to it there. Only root can have made it.
 *   2. Otherwise, the engine package says its engine HAS that socket
 *      (the marker file it ships)
 *        -> talk to nothing. Send nothing. Say so.
 *   3. Otherwise (an engine from before the socket, or no engine)
 *        -> 127.0.0.1:8000, as every panel before this one did.
 *
 * WHY STEP 2 IS NOT "FALL BACK TO THE PORT"
 *
 * The socket is missing exactly when the engine is down. Port 8000 is
 * unprivileged, so that is exactly when another program can be holding it,
 * waiting to be asked. A panel that fell back whenever the socket was missing
 * would walk straight to it, and what it was told -- a network to join, a
 * cable that is "safe" -- it would show the owner as the engine's word. So
 * whether a socket is to be EXPECTED cannot be read off the socket. It is read
 * off a file only root can create or remove, which is there whether the engine
 * is running or not.
 *
 * A program without root cannot move the panel from step 1 or 2 to step 3: it
 * cannot remove the marker, and it cannot make a socket that passes.
 *
 * Step 3 is no better than it ever was, and the Status page says "not
 * verified" there. It exists so a new panel still drives an old engine until
 * the Update card has replaced it.
 */

#pragma once

#include <string>
#include <sys/types.h>

namespace service {

enum class EngineLink {
    Socket,   // the engine's unix socket, checked
    Legacy,   // 127.0.0.1:8000: an engine with no socket; nothing checked
    Refused,  // a socket was expected and no trustworthy one is there
};

struct EngineEndpoint {
    EngineLink link = EngineLink::Refused;
    // What the HTTP client is given. For Socket the host is a placeholder:
    // the connection goes to socket_path.
    std::string base_url;
    std::string socket_path;  // Socket only
    uid_t engine_uid = 0;     // who must be at the other end of the socket
    std::string why;          // Refused only: the reason, for a screen
};

// The engine's fixed places. The socket path is the engine's
// service/api_socket.go; the marker is installed by engine/build-engine-deb.sh.
inline constexpr const char* kEngineSocket = "/run/p4wnp1-engine/api.sock";
inline constexpr const char* kEngineSocketMarker = "/usr/lib/p4wnp1-aloa/api-socket";
inline constexpr const char* kLegacyEngineUrl = "http://127.0.0.1:8000";

// The rule above, with every input given: what the tests drive.
EngineEndpoint resolve_endpoint(const std::string& socket_path,
                                const std::string& marker_path,
                                uid_t engine_uid,
                                const std::string& legacy_url);

// The rule above for this device: the fixed places, uid 0.
//
// The desktop simulator and the host tests can move them (dev_env.h compiles
// these to "not set" on the device):
//   P4WNP1_API            "http://host:port" -> that URL, as Legacy, nothing
//                         else consulted (what the demo and the tests have
//                         always passed); "unix:/path" -> that socket path
//   P4WNP1_ENGINE_UID     who the engine runs as (a fake engine runs as you)
//   P4WNP1_ENGINE_MARKER  where the marker is looked for
EngineEndpoint engine_endpoint();

// For the Status page: where the panel is talking, and how far to believe it.
//   Socket   "engine socket"
//   Legacy   "127.0.0.1:8000, not verified"
//   Refused  the reason
std::string endpoint_label(const EngineEndpoint& endpoint);

// The same, short enough to sit beside the Status headline (about 24
// characters of the mono):
//   Socket   "engine socket"
//   Legacy   "port 8000, not verified"
//   Refused  "no engine socket"
std::string endpoint_stamp(const EngineEndpoint& endpoint);

} // namespace service
