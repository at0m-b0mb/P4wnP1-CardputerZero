/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <functional>
#include <string>

// The panel's screen and keyboard, offered to the engine so the web console's
// Panel page can show this device and drive it.
//
// The engine (root) cannot see the panel's pixels or press its keys, and the
// panel must not run anything as root, so the panel serves a unix socket of
// its own, 0600 in its own runtime directory, which only it and root can open.
// The engine proxies it behind the console's login. The protocol is the OLED
// daemon's, one command per connection:
//
//   SCREEN      -> "OK <n>\n" + n bytes of PNG, or "NO <why>\n" when withheld
//   KEY <name>  -> "OK\n", or "ERR <why>\n" (names: platform::keymap::from_name)
//   INFO        -> "OK <n>\n" + JSON {"kind":"lcd","width":..,"height":..}
//
// Pixels are read and keys are pressed ON THE LVGL THREAD, in pump(): the
// socket thread only queues and waits. A key goes through the same handler a
// keypress on the board does, so the remote can do exactly what the keyboard
// can and nothing more.
namespace platform::mirror {

using InjectFn = std::function<void(uint32_t key)>;
// True while the screen holds something that must not leave the device (the
// first-run admin password). SCREEN then answers NO.
using SecretFn = std::function<bool()>;

// $P4WNP1_MIRROR_SOCKET, else $XDG_RUNTIME_DIR/p4wnp1_panel/mirror.sock, else
// /run/user/<uid>/p4wnp1_panel/mirror.sock.
std::string socket_path();

// Starts the listener thread. False (and a log line) if the socket cannot be
// made; the panel runs on regardless, it just cannot be mirrored.
bool start(InjectFn inject, SecretFn secret);

// Call from the LVGL loop every iteration. Cheap when nothing is waiting.
void pump();

void stop();

} // namespace platform::mirror
