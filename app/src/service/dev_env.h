/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Test and simulator overrides (P4WNP1_API, P4WNP1_ENGINE_INSTALL_CMD,
 * P4WNP1_KEYS, ...) are read through dev_getenv, which the device build
 * compiles to "not set". On the device they were live: whoever could set the
 * panel's environment could send the sudo password to any program
 * (ENGINE_INSTALL_CMD), the engine token to any URL (API), or press through
 * the one-time admin password unseen (KEYS). CMake defines
 * P4WNP1_DEV_OVERRIDES=0 for the device and 1 for the desktop simulator;
 * the unit tests, built without CMake, keep them.
 */
#pragma once

#include <cstdlib>

#ifndef P4WNP1_DEV_OVERRIDES
#define P4WNP1_DEV_OVERRIDES 1
#endif

inline const char* dev_getenv(const char* name) {
#if P4WNP1_DEV_OVERRIDES
    return std::getenv(name);
#else
    (void)name;
    return nullptr;
#endif
}
