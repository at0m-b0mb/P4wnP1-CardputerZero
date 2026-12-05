// The keyboard map, checked against the board's own keymap (read from the
// device tree of a Cardputer Zero: layer 2 puts UP on F, LEFT on Z, DOWN on X,
// RIGHT on C).
#include "../src/platform/keymap.h"

#include <cstdio>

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
    expect(translate(42 /* KEY_LEFTSHIFT */) == 0, "unused keys are ignored");

    std::printf("\n%s\n", failures ? "KEYMAP FAILURES" : "ALL KEYMAP CHECKS PASS");
    return failures ? 1 : 0;
}
