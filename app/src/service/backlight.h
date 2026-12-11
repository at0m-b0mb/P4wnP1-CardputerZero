/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The screen's backlight, for one job: going dark when the device shuts down.
 *
 * Reported from the device (0.9.7): System -> Shut down left the screen lit
 * with the panel's last frame, so the device looked as if it had not shut
 * down. The engine powers off with a raw reboot(POWER_OFF) once its own
 * teardown is done; that halts the CPU, and the LCD keeps showing its last
 * picture under a backlight nobody switched off. The CardputerZero's own
 * launcher writes the backlight to 0 before `systemctl poweroff`; the panel
 * now does the same before it asks the engine.
 *
 * The device exposes /sys/class/backlight/<name>/brightness, writable by the
 * `video` group the desktop user is in. Where there is no backlight (the
 * desktop simulator) every call is a harmless no-op.
 */

#pragma once

#include <string>

namespace service {

constexpr const char* kBacklightRoot = "/sys/class/backlight";

// Sets the first backlight under `root` to `value` and returns the value it
// had before, or -1 when there is no backlight that could be read and set.
int set_backlight(int value, const std::string& root = kBacklightRoot);

// Puts back a value set_backlight returned. Does nothing for -1.
void restore_backlight(int previous, const std::string& root = kBacklightRoot);

} // namespace service
