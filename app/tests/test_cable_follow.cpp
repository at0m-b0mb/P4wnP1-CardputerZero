// The Cable page follows the cable while it is open: a deploy from the web
// console shows on the device at once, but never over the owner's own
// undeployed edits.
#include "../src/view/screens/cable_follow.h"

#include <cstdio>

using screen::follow_cable;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    constexpr int kbd = 1 << 0, rndis = 1 << 1, mouse = 1 << 2, ums = 1 << 5;

    // The reported case: the device sits on Cable showing Keyboard + RNDIS,
    // the console deploys Keyboard + Mass storage.
    expect(follow_cable(kbd | rndis, kbd | rndis, kbd | ums) == (kbd | ums),
           "untouched toggles follow a deploy made elsewhere");
    expect(follow_cable(kbd | rndis | mouse, kbd | rndis, kbd | ums) == (kbd | rndis | mouse),
           "the owner's undeployed edit is kept");
    expect(follow_cable(kbd, -1, rndis) == rndis,
           "no earlier reading: take the cable's");
    expect(follow_cable(kbd | rndis, kbd | rndis, kbd | rndis) == (kbd | rndis),
           "nothing changed: nothing moves");
    expect(follow_cable(0, 0, kbd) == kbd,
           "an empty gadget is a reading too");

    // Control: a rule that always took the cable would pass the first case
    // and must fail the second, so the second is the one with teeth.
    auto always_cable = [](int, int, int fresh) { return fresh; };
    expect(always_cable(kbd | rndis | mouse, kbd | rndis, kbd | ums) != (kbd | rndis | mouse),
           "control: an always-follow rule would lose the owner's edit");

    std::printf("\n%s\n", failures == 0 ? "ALL PASS" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
