/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "engine_endpoint.h"

#include "dev_env.h"
#include "socket_trust.h"

#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>

namespace service {
namespace {

// Anything at the marker's path counts, whatever it is. The marker can only
// make the panel stricter, so there is nothing to gain by being particular:
// whoever could plant one could only make the panel refuse the port, and on
// the device nobody but root can write that directory at all.
bool marker_present(const std::string& path) {
    struct stat st;
    return !path.empty() && ::lstat(path.c_str(), &st) == 0;
}

} // namespace

EngineEndpoint resolve_endpoint(const std::string& socket_path,
                                const std::string& marker_path,
                                uid_t engine_uid,
                                const std::string& legacy_url) {
    EngineEndpoint endpoint;
    endpoint.engine_uid = engine_uid;

    const SocketTrust trust = verify_engine_socket(socket_path, engine_uid);
    if (trust.ok) {
        endpoint.link = EngineLink::Socket;
        endpoint.socket_path = socket_path;
        endpoint.base_url = "http://localhost";
        return endpoint;
    }

    if (marker_present(marker_path)) {
        endpoint.link = EngineLink::Refused;
        // "No socket" is the engine being down, the ordinary case. Anything
        // else at the path is worth its own words.
        endpoint.why = trust.present ? trust.why : "the engine is not running";
        return endpoint;
    }

    endpoint.link = EngineLink::Legacy;
    endpoint.base_url = legacy_url;
    return endpoint;
}

EngineEndpoint engine_endpoint() {
    std::string socket_path = kEngineSocket;
    std::string marker_path = kEngineSocketMarker;
    uid_t engine_uid = 0;

    if (const char* api = dev_getenv("P4WNP1_API"); api && api[0] != '\0') {
        const std::string value = api;
        const std::string scheme = "unix:";
        if (value.compare(0, scheme.size(), scheme) != 0) {
            // A URL: the simulator's and the tests' fake engine. Taken as
            // given, as it always was.
            EngineEndpoint endpoint;
            endpoint.link = EngineLink::Legacy;
            endpoint.base_url = value;
            while (!endpoint.base_url.empty() && endpoint.base_url.back() == '/') {
                endpoint.base_url.pop_back();
            }
            return endpoint;
        }
        socket_path = value.substr(scheme.size());
    }
    if (const char* marker = dev_getenv("P4WNP1_ENGINE_MARKER"); marker && marker[0] != '\0') {
        marker_path = marker;
    }
    if (const char* uid = dev_getenv("P4WNP1_ENGINE_UID"); uid && uid[0] != '\0') {
        char* end = nullptr;
        errno = 0;
        const unsigned long parsed = std::strtoul(uid, &end, 10);
        if (errno == 0 && end && *end == '\0') {
            engine_uid = static_cast<uid_t>(parsed);
        }
    }

    return resolve_endpoint(socket_path, marker_path, engine_uid, kLegacyEngineUrl);
}

std::string endpoint_label(const EngineEndpoint& endpoint) {
    switch (endpoint.link) {
    case EngineLink::Socket:
        return "engine socket";
    case EngineLink::Legacy: {
        std::string where = endpoint.base_url;
        const std::string scheme = "http://";
        if (where.compare(0, scheme.size(), scheme) == 0) {
            where.erase(0, scheme.size());
        }
        return where + ", not verified";
    }
    case EngineLink::Refused:
        return endpoint.why;
    }
    return {};
}

std::string endpoint_stamp(const EngineEndpoint& endpoint) {
    switch (endpoint.link) {
    case EngineLink::Socket:
        return "engine socket";
    case EngineLink::Legacy: {
        // The port is what tells one listener from another on this device;
        // the host is always this device. Digits after the last colon, or
        // the whole address when there are none.
        const std::string& url = endpoint.base_url;
        const auto colon = url.rfind(':');
        std::string port = colon == std::string::npos ? std::string() : url.substr(colon + 1);
        const bool digits = !port.empty() && port.size() <= 5 &&
                            port.find_first_not_of("0123456789") == std::string::npos;
        return digits ? "port " + port + ", not verified" : "not verified";
    }
    case EngineLink::Refused:
        return "no engine socket";
    }
    return {};
}

} // namespace service
