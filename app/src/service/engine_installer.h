/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Installing the engine from the panel.
 *
 * The store installs one package and refuses root services, and the engine is
 * root services, so the store package carries the engine .deb as data
 * (/usr/share/p4wnp1_panel/engine/) and the panel installs it with the owner's
 * password: packaging/install-engine.sh run through `sudo -S`. This file is
 * the panel's half: what is bundled, what is installed, which dependencies
 * are already here, and the helper's progress lines read into events.
 *
 * The pure parts (manifest, progress lines, version order) are unit-tested in
 * tests/test_engine_setup.cpp; the parts that ask the system (dpkg-query,
 * sudo) have environment overrides so the desktop simulator can show every
 * screen.
 */

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace service::engine {

// What the store package carries: engine.manifest, written by build-deb.sh.
struct Bundle {
    bool present{false};
    std::string package{"p4wnp1-aloa"};
    std::string version;
    std::string sha256;
    long size_kb{0};
    std::vector<std::string> depends;  // bare package names, in manifest order
};

Bundle parse_manifest(const std::string& text);
Bundle read_bundle();                    // P4WNP1_ENGINE_DIR overrides the directory

// The installed engine's version, empty when it is not installed (anything
// short of "install ok installed" counts as not installed).
// P4WNP1_ENGINE_INSTALLED overrides: unset = ask dpkg, "" = none, else a version.
std::string installed_version();

// Debian version order: <0, 0, >0. Uses dpkg when it is there; the fallback
// compares the way dpkg does for the shapes this project uses (digits as
// numbers, '~' before anything, even the end).
int compare_versions(const std::string& a, const std::string& b);

enum class Need { None, Install, Update };
Need need(const Bundle& bundle, const std::string& installed);

// Each dependency and whether it is fully installed. One dpkg-query call.
// P4WNP1_ENGINE_MISSING="a,b" fakes which are missing (simulator).
std::vector<std::pair<std::string, bool>> dependency_status(const std::vector<std::string>& names);

// sudo with no password at all (sudo -n -k true). -k matters: without it a
// cached ticket would pass as "passwordless" and skip the password screen.
bool sudo_without_password();

std::string current_user();

// The command that runs the helper as root. P4WNP1_ENGINE_INSTALL_CMD
// (space-separated) replaces it in the simulator and the tests.
std::vector<std::string> install_command();

// One line of the helper's output.
struct Event {
    enum class Kind { Other, Hello, Missing, Step, Download, Package, Done, Reboot, Fail };
    Kind kind{Kind::Other};
    std::string word;                  // step name, package, version or fail code
    int percent{-1};
    std::string text;                  // apt's description, or the failure text
    std::vector<std::string> list;     // Missing
};

Event parse_line(const std::string& line);

// What a fail code means to the owner: a short headline and what to do.
struct Failure {
    std::string headline;
    std::string advice;
};
Failure explain_failure(const std::string& code, const std::string& fallback);

// What went wrong when the helper never said hello: sudo refused before it
// ran. Read from sudo's stderr.
enum class SudoRefusal { None, WrongPassword, NotAllowed, Other };
SudoRefusal classify_sudo_error(const std::string& stderr_text, int exit_code, bool said_hello);

inline constexpr const char* kLogPath = "/var/log/p4wnp1_panel-engine-install.log";

} // namespace service::engine
