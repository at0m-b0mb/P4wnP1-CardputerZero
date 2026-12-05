#pragma once

#include <cstdint>

// The Cardputer Zero keyboard -> panel key translation, kept free of LVGL and
// <linux/input.h> so the host test suite can check it on any machine.
//
// The TCA8418 driver puts the arrows on a layer: with Fn held, F/Z/X/C send
// KEY_UP/LEFT/DOWN/RIGHT; without Fn the same four keys send the letters. The
// operator presses the key with the arrow printed on it and does not expect
// to need Fn, so the panel -- which has no text entry anywhere -- reads those
// four letters as arrows too. That is also why no action may live on F, Z, X
// or C: X used to mean "stop everything", so pressing "down" stopped jobs.
namespace platform::keymap {

// LVGL's key codes, mirrored so this header needs no LVGL. linux_input.cpp
// static_asserts each against the real LV_KEY_* value.
constexpr uint32_t kUp = 17;
constexpr uint32_t kDown = 18;
constexpr uint32_t kRight = 19;
constexpr uint32_t kLeft = 20;
constexpr uint32_t kEsc = 27;
constexpr uint32_t kDel = 127;
constexpr uint32_t kEnter = 10;
constexpr uint32_t kTab = '\t';

constexpr uint32_t kSpecialKeyBase = 0x200000U;
constexpr uint32_t kPrintScreen = kSpecialKeyBase | 18U;
constexpr uint32_t kHelp = kSpecialKeyBase | 19U;

// Linux evdev codes used by the board (linux/input-event-codes.h).
namespace ev {
constexpr uint16_t kEsc = 1, k4 = 5, k5 = 6, k6 = 7, k7 = 8, k8 = 9;
constexpr uint16_t kBackspace = 14, kTab = 15, kY = 21, kEnter = 28;
constexpr uint16_t kE = 18, kS = 31, kF = 33, kH = 35, kL = 38, kZ = 44, kX = 45, kC = 46;
constexpr uint16_t kB = 48, kN = 49, kSpace = 57, kKpEnter = 96, kSysrq = 99;
constexpr uint16_t kUp = 103, kLeft = 105, kRight = 106, kDown = 108;
constexpr uint16_t kDelete = 111, kHelp = 138;
} // namespace ev

// 0 means "the panel ignores this key".
constexpr uint32_t translate(uint16_t code) {
    switch (code) {
        case ev::kEsc: return kEsc;
        case ev::kUp: case ev::kF: return kUp;
        case ev::kDown: case ev::kX: return kDown;
        case ev::kLeft: case ev::kZ: return kLeft;
        case ev::kRight: case ev::kC: return kRight;
        case ev::kEnter: case ev::kKpEnter: return kEnter;
        case ev::kSpace: return ' ';
        case ev::kTab: return kTab;
        case ev::kY: return 'y';
        case ev::kN: return 'n';
        case ev::kS: return 's';          // Stop: payloads and jobs
        case ev::kL: return 'l';          // Load: stored USB preset on Cable
        case ev::kE: return 'e';          // Ethernet: toggle on Network page
        case ev::kB: return 'b';          // pin a loadout to Boot
        case ev::kBackspace: case ev::kDelete: return kDel;  // delete a loadout
        case ev::k4: return '4';
        case ev::k5: return '5';
        case ev::k6: return '6';
        case ev::k7: return '7';
        case ev::k8: return '8';
        case ev::kSysrq: return kPrintScreen;
        case ev::kHelp: case ev::kH: return kHelp;
        default: return 0;
    }
}

} // namespace platform::keymap
