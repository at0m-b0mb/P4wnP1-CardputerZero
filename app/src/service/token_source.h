/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Which file to read the service's bearer token from.
 *
 * Six screens used to answer this themselves ("env P4WNP1_TOKEN, else
 * /run/p4wnp1/local.token"), which drove the 0.6.1 "No service" bug on the
 * device: /run/p4wnp1/local.token is root-owned and APPLaunch starts the
 * panel as the `at0m` user, so the raw binary always got Permission denied
 * while a perfectly valid token was sitting at ~/.config/p4wnp1_panel/token
 * that nothing looked at. Consolidating the choice here means the three
 * places a token might live are tried in one order, in one place, and the
 * six screens cannot drift from each other again.
 */

#pragma once

#include <string>

namespace service {

// Return the first readable token path from this order:
//
//   1. $P4WNP1_TOKEN                        (env override; demo wrapper, tests)
//   2. $HOME/.config/p4wnp1_panel/token     (per-user, readable by APPLaunch)
//   3. /run/p4wnp1/local.token              (root-only; works when run as root)
//
// If none exists or is readable, returns #3 unchanged -- the RpcClient's
// open-and-fail path then produces a familiar "no credential" message rather
// than an empty string the shell cannot diagnose.
std::string default_token_path();

} // namespace service
