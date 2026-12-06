/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "reach.h"
#include "dev_env.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace service {

std::string lan_console_address(bool* on_wifi) {
    std::string fallback;
    std::string wlan;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs* it = list; it; it = it->ifa_next) {
            if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !it->ifa_name) {
                continue;
            }
            if ((it->ifa_flags & IFF_LOOPBACK) || !(it->ifa_flags & IFF_UP)) {
                continue;
            }
            // uap0 is the hotspot itself (192.168.44.1 and 172.24.0.1); those
            // mean nothing to a device on the home network.
            if (std::strcmp(it->ifa_name, "uap0") == 0) {
                continue;
            }
            char buf[INET_ADDRSTRLEN] = {};
            const auto* sin = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
            if (!inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                continue;
            }
            if (std::strcmp(it->ifa_name, "wlan0") == 0 && wlan.empty()) {
                wlan = buf;
            }
            else if (fallback.empty()) {
                fallback = buf;
            }
        }
        freeifaddrs(list);
    }
    if (on_wifi) {
        *on_wifi = !wlan.empty();
    }
    const std::string& ip = !wlan.empty() ? wlan : fallback;
    return ip.empty() ? std::string() : ip + ":8000";
}

std::string live_ipv4(const char* ifname) {
    std::string out;
    ifaddrs* list = nullptr;
    if (!ifname || getifaddrs(&list) != 0) {
        return out;
    }
    for (ifaddrs* it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !it->ifa_name ||
            std::strcmp(it->ifa_name, ifname) != 0 || !(it->ifa_flags & IFF_UP)) {
            continue;
        }
        char buf[INET_ADDRSTRLEN] = {};
        const auto* sin = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
            out = buf;
            break;
        }
    }
    freeifaddrs(list);
    return out;
}

std::string share_hotspot_status_cmd() {
    std::string helper = "/usr/lib/p4wnp1-aloa/share-hotspot";
    if (const char* v = dev_getenv("P4WNP1_SHARE_HOTSPOT")) {
        bool plain = v[0] == '/';
        for (const char* c = v; plain && *c; ++c) {
            plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                    (*c >= '0' && *c <= '9') || *c == '/' || *c == '.' ||
                    *c == '_' || *c == '-';
        }
        if (plain) {
            helper = v;
        }
    }
    return helper + " status 2>/dev/null";
}

SharingHotspot read_sharing_hotspot() {
    SharingHotspot out;
    FILE* f = popen(share_hotspot_status_cmd().c_str(), "r");
    if (!f) {
        return out;
    }
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "active=", 7) == 0) {
            out.known = true;
            out.active = std::strncmp(line + 7, "yes", 3) == 0;
        }
        else if (std::strncmp(line, "sharing=", 8) == 0) {
            out.sharing = std::strncmp(line + 8, "no", 2) != 0;
        }
    }
    pclose(f);
    return out;
}

} // namespace service
