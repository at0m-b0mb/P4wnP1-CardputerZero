// The keyboard map, checked against the board's own keymap (read from the
// device tree of a Cardputer Zero: layer 2 puts UP on F, LEFT on Z, DOWN on X,
// RIGHT on C).
#include "../src/platform/keymap.h"

#include <cstdio>
#include <string>

using namespace platform::keymap;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    // The printed arrows, with Fn (driver sends KEY_*) and without (letters).
    expect(translate(ev::kUp) == kUp, "Fn+F (KEY_UP) is up");
    expect(translate(ev::kF) == kUp, "F alone is up");
    expect(translate(ev::kDown) == kDown, "Fn+X (KEY_DOWN) is down");
    expect(translate(ev::kX) == kDown, "X alone is down");
    expect(translate(ev::kLeft) == kLeft, "Fn+Z (KEY_LEFT) is left");
    expect(translate(ev::kZ) == kLeft, "Z alone is left");
    expect(translate(ev::kRight) == kRight, "Fn+C (KEY_RIGHT) is right");
    expect(translate(ev::kC) == kRight, "C alone is right");

    // No action may share a key with an arrow: the bug this replaced was X
    // meaning both "down" and "stop everything".
    const uint16_t arrow_keys[] = {ev::kF, ev::kZ, ev::kX, ev::kC};
    for (uint16_t code : arrow_keys) {
        const uint32_t k = translate(code);
        expect(k == kUp || k == kDown || k == kLeft || k == kRight,
               "an arrow-printed key only ever means an arrow");
    }

    expect(translate(ev::kS) == 's', "S is stop");
    expect(translate(ev::kBackspace) == kDel, "Backspace is delete");
    expect(translate(ev::kDelete) == kDel, "Fn+Backspace (KEY_DELETE) is delete");
    expect(translate(ev::kH) == kHelp, "H opens help");
    expect(translate(ev::kHelp) == kHelp, "Fn+H (KEY_HELP) opens help");
    expect(translate(ev::kEnter) == kEnter, "Enter");
    expect(translate(ev::kTab) == kTab, "Tab");
    expect(translate(ev::kEsc) == kEsc, "Esc");
    expect(translate(ev::kY) == 'y' && translate(ev::kN) == 'n', "Y and N answer");
    expect(translate(ev::kSpace) == ' ', "Space toggles");
    expect(translate(ev::kB) == 'b', "B pins to boot");
    expect(translate(ev::kE) == 'e', "E toggles Ethernet");
    expect(translate(ev::kL) == 'l', "L loads a preset");
    // D was promised by the Cable help and footer and missing here, so the
    // disk picker never worked on the device.
    expect(translate(ev::kD) == 'd', "D picks the mass-storage disk");
    expect(translate(42 /* KEY_LEFTSHIFT */) == 0, "unused keys are ignored");

    // Every letter the panel acts on must reach it from the real keyboard.
    // Q was missing: the join card worked in every simulator run (keys are
    // injected past this table) and never on the device. I was the same trap:
    // the Payload Studio inspector key worked in capture runs and did nothing
    // on hardware until it was added here.
    const struct { uint16_t code; char letter; } letters[] = {
        {ev::kQ, 'q'}, {ev::kY, 'y'}, {ev::kN, 'n'}, {ev::kS, 's'},
        {ev::kL, 'l'}, {ev::kE, 'e'}, {ev::kB, 'b'}, {ev::kD, 'd'},
        {ev::kI, 'i'}, {ev::kR, 'r'},
    };
    for (const auto& l : letters) {
        expect(translate(l.code) == static_cast<uint32_t>(l.letter),
               "a letter the panel handles is passed through by the keyboard map");
    }
    expect(translate(ev::kI) == 'i', "I reaches the payload inspector on the device");
    expect(translate(ev::kR) == 'r', "R reaches the payload rehearsal on the device");
    expect(translate(ev::kSlash) == '/', "/ opens the payload filter on the device");

    // Remote-control names (web console Panel page).
    expect(from_name("up") == kUp && from_name("down") == kDown, "remote: arrows");
    expect(from_name("left") == kLeft && from_name("right") == kRight, "remote: left/right");
    expect(from_name("enter") == kEnter && from_name("esc") == kEsc, "remote: enter/esc");
    expect(from_name("tab") == kTab && from_name("del") == kDel, "remote: tab/del");
    expect(from_name("backspace") == kDel, "remote: backspace is delete, as on the board");
    expect(from_name("space") == ' ' && from_name("help") == kHelp, "remote: space/help");
    expect(from_name("Q") == 'q' && from_name("q") == 'q', "remote: letters lowercased");
    expect(from_name("5") == '5', "remote: digits");
    // A remote letter is the key the board sends for it, through the same
    // table, so the remote and the keyboard can never mean different things.
    expect(from_name("f") == kUp && from_name("x") == kDown, "remote: f/x are arrows, as on the board");
    expect(from_name("z") == kLeft && from_name("C") == kRight, "remote: z/c are arrows, as on the board");
    expect(from_name("h") == kHelp, "remote: h opens help, as on the board");
    expect(from_name("d") == 'd' && from_name("l") == 'l', "remote: d and l reach the Cable page");
    expect(from_name("w") == 0 && from_name("1") == 0, "remote: keys the panel ignores are refused");
    expect(from_name("!") == 0 && from_name("~") == 0, "remote: symbols the board cannot send are refused");
    {
        // Every single character the remote accepts is one the keyboard
        // itself can produce.
        bool all_reachable = true;
        for (int c = 0x21; c < 0x7F; ++c) {
            const uint32_t code = from_name(std::string(1, static_cast<char>(c)));
            if (code == 0) continue;
            bool found = false;
            for (int ev_code = 0; ev_code < 256 && !found; ++ev_code) {
                found = translate(static_cast<uint16_t>(ev_code)) == code;
            }
            all_reachable = all_reachable && found;
        }
        expect(all_reachable, "remote: every accepted character maps to a code the keyboard sends");
    }
    expect(from_name("") == 0, "remote: empty refused");
    expect(from_name("shutdown") == 0, "remote: unknown name refused");
    expect(from_name(" ") == 0 && from_name("\n") == 0, "remote: whitespace/control refused");
    expect(from_name("\xC3") == 0, "remote: non-ASCII refused");

    // Text entry: the password field. Letters that are commands or arrows
    // elsewhere are letters here, Shift applies, symbols are reachable.
    expect(translate_text(ev::kF, false) == 'f', "text: F is f, not up");
    expect(translate_text(ev::kZ, false) == 'z', "text: Z is z, not left");
    expect(translate_text(ev::kX, true) == 'X', "text: Shift+X is X");
    expect(translate_text(ev::kH, false) == 'h', "text: H is h, not help");
    expect(translate_text(ev::kQ, false) == 'q', "text: Q is q");
    expect(translate_text(text::k1, true) == '!', "text: Shift+1 is !");
    expect(translate_text(text::k0, false) == '0', "text: 0");
    expect(translate_text(text::kSlash, true) == '?', "text: Shift+/ is ?");
    expect(translate_text(ev::kBackspace, false) == kDel, "text: Backspace deletes");
    expect(translate_text(ev::kUp, false) == kUp, "text: Fn arrows still arrows");
    expect(translate_text(ev::kEnter, false) == kEnter, "text: Enter submits");
    expect(translate_text(ev::kEsc, false) == kEsc, "text: Esc is Esc");
    expect(is_shift(text::kLeftShift) && is_shift(text::kRightShift), "both shifts are shift");
    for (uint16_t c = 2; c <= 53; ++c) {
        const uint32_t k = translate_text(c, false);
        if (k >= 0x20 && k <= 0x7e) continue;
        if (k == 0 || k == kDel || k == kEnter || k == kEsc || k == kTab) continue;
        expect(false, "text: a key in the typing block maps to something odd");
    }

    std::printf("\n%s\n", failures ? "KEYMAP FAILURES" : "ALL KEYMAP CHECKS PASS");
    return failures ? 1 : 0;
}
