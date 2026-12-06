/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "creds_source.h"
#include "dev_env.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace service {
namespace {

std::string config_dir() {
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::string(home) + "/.config/p4wnp1_panel";
    }
    // No HOME: fall back to the conventional location rather than an empty
    // path, so a mis-set environment fails visibly on open rather than writing
    // to the filesystem root.
    return "/root/.config/p4wnp1_panel";
}

std::string trim(std::string value) {
    const auto not_space = [](unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
    std::size_t begin = 0;
    while (begin < value.size() && !not_space(static_cast<unsigned char>(value[begin]))) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin && !not_space(static_cast<unsigned char>(value[end - 1]))) {
        --end;
    }
    return value.substr(begin, end - begin);
}

} // namespace

std::string default_firstrun_creds_path() {
    if (const char* env = dev_getenv("P4WNP1_FIRSTRUN_CREDS"); env && env[0] != '\0') {
        return env;
    }
    return config_dir() + "/firstrun-creds";
}

std::string default_firstrun_ack_path() {
    if (const char* env = dev_getenv("P4WNP1_FIRSTRUN_ACK"); env && env[0] != '\0') {
        return env;
    }
    return config_dir() + "/firstrun-ack";
}

FirstRunCreds parse_firstrun_creds(const std::string& text) {
    FirstRunCreds creds;
    std::istringstream input(text);
    std::string line;
    while (std::getline(input, line)) {
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const auto sep = trimmed.find('=');
        if (sep == std::string::npos) {
            continue;
        }
        const std::string key = trim(trimmed.substr(0, sep));
        // The value keeps its interior spaces; only the ends are trimmed. A
        // password is taken exactly as written after the '='.
        const std::string value = trim(trimmed.substr(sep + 1));
        if (key == "web_user") {
            creds.web_user = value;
        }
        else if (key == "web_pass") {
            creds.web_pass = value;
        }
        else if (key == "wifi_ssid") {
            creds.wifi_ssid = value;
        }
        else if (key == "wifi_psk") {
            creds.wifi_psk = value;
        }
        else if (key == "ssh_user") {
            creds.ssh_user = value;
        }
        else if (key == "ssh_pass") {
            creds.ssh_pass = value;
        }
        // erase= and any unknown key are the root helper's concern, not ours.
    }
    // "Present" means there is actually something to show. A username is the
    // floor: without it the handoff carried nothing useful.
    creds.present = !creds.web_user.empty() || !creds.web_pass.empty() ||
                    !creds.wifi_psk.empty();
    return creds;
}

FirstRunCreds read_firstrun_creds(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return FirstRunCreds{};
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return parse_firstrun_creds(buffer.str());
}

bool firstrun_acknowledged() {
    struct stat st {};
    return ::stat(default_firstrun_ack_path().c_str(), &st) == 0;
}

bool pending_firstrun_creds(const std::string& path) {
    // Acknowledged and waiting for the root helper to shred the copy is not
    // "waiting to be seen": it was seen.
    return !firstrun_acknowledged() && !read_firstrun_creds(path).web_pass.empty();
}

bool acknowledge_firstrun(std::string* error) {
    // Only the marker. The per-user copy is the root helper's to SHRED
    // (panel-handoff.sh: shred_or_rm on the copy once it sees this marker).
    // This used to std::remove() the copy first, which left the helper
    // nothing to shred -- a plain unlink leaves the bytes on the card -- and
    // if the marker then failed to write, the copy was gone while the root
    // original survived to be copied down again.
    //
    // Write the marker the root helper watches for. Its mere existence is the
    // signal, so the contents are only a human-readable note.
    const std::string ack_path = default_firstrun_ack_path();
    std::ofstream ack(ack_path, std::ios::trunc);
    if (!ack) {
        if (error) {
            *error = "could not write acknowledgement marker at " + ack_path;
        }
        return false;
    }
    ack << "acknowledged\n";
    if (!ack) {
        if (error) {
            *error = "failed while writing acknowledgement marker";
        }
        return false;
    }
    return true;
}

} // namespace service
