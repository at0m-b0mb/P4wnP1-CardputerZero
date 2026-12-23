#pragma once

#include <cstdint>
#include <string>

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
constexpr uint16_t kBackspace = 14, kTab = 15, kQ = 16, kY = 21, kEnter = 28;
constexpr uint16_t kE = 18, kR = 19, kI = 23, kS = 31, kD = 32, kF = 33, kH = 35, kL = 38;
constexpr uint16_t kZ = 44, kX = 45, kC = 46, kSlash = 53;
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
        // Network page: the join card (QR, Wi-Fi key, console address). It was
        // missing here, so Q did nothing on the device while every simulator
        // run -- which injects keys past this table -- showed it working.
        case ev::kQ: return 'q';
        case ev::kN: return 'n';
        case ev::kS: return 's';          // Stop: payloads and jobs
        case ev::kL: return 'l';          // Load: stored USB preset on Cable
        // Disk: the Cable page's mass-storage image picker. Promised by the
        // Cable help and footer ("D change") and handled in app.cpp, but it
        // was missing here, so on the device D did nothing -- the same trap
        // as Q above.
        case ev::kD: return 'd';
        case ev::kE: return 'e';          // Ethernet: toggle on Network page
        case ev::kI: return 'i';          // Inspect: the Payloads page detail view
        case ev::kR: return 'r';          // Rehearse: play a payload on screen, nothing attached
        case ev::kSlash: return '/';      // Filter: open the payload name filter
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

// The evdev code the board sends for one printable character, or 0 when the
// keyboard has no such key without a modifier. US layout, which is what the
// TCA8418 driver reports. Only what from_name needs: letters and digits (Space
// has a name of its own there).
constexpr uint16_t evdev_for_char(char c) {
    switch (c) {
        case 'q': return 16; case 'w': return 17; case 'e': return 18; case 'r': return 19;
        case 't': return 20; case 'y': return 21; case 'u': return 22; case 'i': return 23;
        case 'o': return 24; case 'p': return 25;
        case 'a': return 30; case 's': return 31; case 'd': return 32; case 'f': return 33;
        case 'g': return 34; case 'h': return 35; case 'j': return 36; case 'k': return 37;
        case 'l': return 38;
        case 'z': return 44; case 'x': return 45; case 'c': return 46; case 'v': return 47;
        case 'b': return 48; case 'n': return 49; case 'm': return 50;
        case '1': return 2; case '2': return 3; case '3': return 4; case '4': return 5;
        case '5': return 6; case '6': return 7; case '7': return 8; case '8': return 9;
        case '9': return 10; case '0': return 11;
        default: return 0;
    }
}

// A key named by the web console's remote control, as the panel code for it.
// Names for the keys that have no character; a single character is looked up
// as the key the board would send for it and then run through translate(),
// so a remote "f" is UP and a remote "h" opens help, exactly as on the
// keyboard. It used to pass any printable character straight through, which
// gave the remote keys the board cannot produce and letters that meant
// something different from the same key pressed on the device.
// 0 for anything else, so an unknown name is refused, never guessed at.
// Text entry (the setup screen's password field). Every printable key is the
// character it is, Shift applied, and nothing is an arrow or a command: a
// password with an f, z, x, c, h or q in it has to be typeable. Arrows still
// arrive as KEY_UP.. with Fn held, Backspace deletes, Enter and Esc are keys.
namespace text {
constexpr uint16_t kMinus = 12, kEqual = 13, kQ = 16, kP = 25, kLeftBrace = 26;
constexpr uint16_t kRightBrace = 27, kA = 30, kL = 38, kSemicolon = 39, kApostrophe = 40;
constexpr uint16_t kGrave = 41, kLeftShift = 42, kBackslash = 43, kZ = 44, kM = 50;
constexpr uint16_t kComma = 51, kDot = 52, kSlash = 53, kRightShift = 54, k1 = 2, k0 = 11;
} // namespace text

constexpr bool is_shift(uint16_t code) {
    return code == text::kLeftShift || code == text::kRightShift;
}

constexpr uint32_t translate_text(uint16_t code, bool shift) {
    constexpr const char* top = "qwertyuiop";
    constexpr const char* mid = "asdfghjkl";
    constexpr const char* low = "zxcvbnm";
    constexpr const char* digits = "1234567890";
    constexpr const char* shifted = "!@#$%^&*()";
    if (code >= text::kQ && code <= text::kP) {
        const char c = top[code - text::kQ];
        return static_cast<uint32_t>(shift ? c - 32 : c);
    }
    if (code >= text::kA && code <= text::kL) {
        const char c = mid[code - text::kA];
        return static_cast<uint32_t>(shift ? c - 32 : c);
    }
    if (code >= text::kZ && code <= text::kM) {
        const char c = low[code - text::kZ];
        return static_cast<uint32_t>(shift ? c - 32 : c);
    }
    if (code >= text::k1 && code <= text::k0) {
        return static_cast<uint32_t>(shift ? shifted[code - text::k1] : digits[code - text::k1]);
    }
    switch (code) {
        case text::kMinus: return shift ? '_' : '-';
        case text::kEqual: return shift ? '+' : '=';
        case text::kLeftBrace: return shift ? '{' : '[';
        case text::kRightBrace: return shift ? '}' : ']';
        case text::kSemicolon: return shift ? ':' : ';';
        case text::kApostrophe: return shift ? '"' : '\'';
        case text::kGrave: return shift ? '~' : '`';
        case text::kBackslash: return shift ? '|' : '\\';
        case text::kComma: return shift ? '<' : ',';
        case text::kDot: return shift ? '>' : '.';
        case text::kSlash: return shift ? '?' : '/';
        case ev::kSpace: return ' ';
        case ev::kEsc: return kEsc;
        case ev::kUp: return kUp;
        case ev::kDown: return kDown;
        case ev::kLeft: return kLeft;
        case ev::kRight: return kRight;
        case ev::kEnter: case ev::kKpEnter: return kEnter;
        case ev::kTab: return kTab;
        case ev::kBackspace: case ev::kDelete: return kDel;
        case ev::kSysrq: return kPrintScreen;
        default: return 0;
    }
}

inline uint32_t from_name(const std::string& name) {
    if (name == "up") return kUp;
    if (name == "down") return kDown;
    if (name == "left") return kLeft;
    if (name == "right") return kRight;
    if (name == "enter") return kEnter;
    if (name == "esc") return kEsc;
    if (name == "tab") return kTab;
    if (name == "del" || name == "backspace") return kDel;
    if (name == "space") return ' ';
    if (name == "help") return kHelp;
    if (name.size() == 1) {
        char c = name[0];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const uint16_t code = evdev_for_char(c);
        return code ? translate(code) : 0;
    }
    return 0;
}

} // namespace platform::keymap
