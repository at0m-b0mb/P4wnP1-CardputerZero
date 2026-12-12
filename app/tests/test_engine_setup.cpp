// The engine installer's panel half: the bundle manifest, the helper's
// progress lines, Debian version order and why sudo refused.
#include "../src/service/engine_installer.h"

#include <cstdio>
#include <cstdlib>

using namespace service::engine;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

int main() {
    const Bundle b = parse_manifest(
        "package=p4wnp1-aloa\nversion=0.9.1~rc7-8\n"
        "sha256=9318cb1ef007d51a4a0fd862c840d99ef60cbab5e06180c261bfa2f06a23619f\n"
        "size_kb=10221\ndepends=hostapd dnsmasq-base  iw\n");
    expect(b.present, "a manifest with a version and a 64-hex checksum is a bundle");
    expect(b.version == "0.9.1~rc7-8", "version read");
    expect(b.size_kb == 10221, "size read");
    expect(b.depends.size() == 3 && b.depends[2] == "iw", "depends split on any whitespace");
    expect(!parse_manifest("version=1\nsha256=abc\n").present, "a short checksum is no bundle");
    expect(!parse_manifest("").present, "an empty manifest is no bundle");

    // Version order, the way dpkg sorts it.
    expect(compare_versions("0.9.1~rc7-8", "0.9.1~rc7-10") < 0, "rc7-8 < rc7-10 (numbers, not text)");
    expect(compare_versions("0.9.1~rc7-8", "0.9.1-1") < 0, "~rc sorts before the release");
    expect(compare_versions("0.9.1", "0.9.1~rc9") > 0, "a release is newer than its rc");
    expect(compare_versions("1:0.1", "0.9.9") > 0, "epoch wins");
    expect(compare_versions("0.9.1~rc7-8", "0.9.1~rc7-8") == 0, "equal is equal");
    expect(compare_versions("0.9.0-4-g865354c", "0.9.1~rc1-1") < 0, "0.9.0 git build < 0.9.1 rc");

    Bundle on;
    on.present = true;
    on.version = "0.9.1~rc7-8";
    expect(need(on, "") == Need::Install, "nothing installed: install");
    expect(need(on, "0.9.1~rc7-7") == Need::Update, "older installed: update");
    expect(need(on, "0.9.1~rc7-8") == Need::None, "same installed: nothing");
    expect(need(on, "0.9.2") == Need::None, "newer installed (hand-installed): never downgrade");
    expect(need(Bundle{}, "") == Need::None, "no bundle: nothing to offer");

    // The helper's lines.
    Event e = parse_line("P4 hello");
    expect(e.kind == Event::Kind::Hello, "hello");
    e = parse_line("P4 missing hostapd bluez-tools");
    expect(e.kind == Event::Kind::Missing && e.list.size() == 2 && e.list[1] == "bluez-tools", "missing list");
    e = parse_line("P4 missing");
    expect(e.kind == Event::Kind::Missing && e.list.empty(), "nothing missing");
    e = parse_line("P4 pm hostapd 42 Unpacking hostapd (arm64)");
    expect(e.kind == Event::Kind::Package && e.word == "hostapd" && e.percent == 42 &&
           e.text == "Unpacking hostapd (arm64)", "package progress");
    e = parse_line("P4 dl 17 Retrieving file 1 of 3");
    expect(e.kind == Event::Kind::Download && e.percent == 17 && e.text == "Retrieving file 1 of 3", "download progress");
    e = parse_line("P4 step install");
    expect(e.kind == Event::Kind::Step && e.word == "install", "step");
    e = parse_line("P4 done 0.9.1~rc7-8\r");
    expect(e.kind == Event::Kind::Done && e.word == "0.9.1~rc7-8", "done, CR stripped");
    e = parse_line("P4 fail offline could not download what the engine needs");
    expect(e.kind == Event::Kind::Fail && e.word == "offline" && e.text == "could not download what the engine needs", "fail");
    expect(parse_line("Reading package lists...").kind == Event::Kind::Other, "apt chatter is ignored");
    expect(parse_line("XP4 hello").kind == Event::Kind::Other, "only lines that start with P4");
    expect(parse_line("P4 pm x 250 y").percent == 100, "percent capped at 100");

    // Why sudo refused.
    expect(classify_sudo_error("Sorry, try again.\nsudo: no password was provided\n", 1, false) ==
           SudoRefusal::WrongPassword, "wrong password");
    expect(classify_sudo_error("sudo: 1 incorrect password attempt\n", 1, false) ==
           SudoRefusal::WrongPassword, "incorrect attempt");
    expect(classify_sudo_error("at0m is not in the sudoers file.\n", 1, false) ==
           SudoRefusal::NotAllowed, "not a sudoer");
    expect(classify_sudo_error("Sorry, try again.", 1, true) == SudoRefusal::None,
           "after hello it is the helper's failure, not sudo's");
    expect(!explain_failure("offline", "").headline.empty(), "every code has words");
    expect(explain_failure("apt", "the install stopped").advice == "The install stopped.",
           "a helper's own text becomes a sentence");
    expect(!explain_failure("weird", "").advice.empty(), "an unknown code still says something");
    expect(explain_failure("dpkgbroken", "").headline == "Another package is half-installed",
           "dpkgbroken is explained, not the generic text");
    expect(explain_failure("dpkgbroken", "").advice.size() <= 56, "dpkgbroken advice fits the card");

    // Faked dependency status (the simulator's path).
    setenv("P4WNP1_ENGINE_MISSING", "hostapd,iw", 1);
    const auto st = dependency_status({"hostapd", "dnsmasq-base", "iw"});
    expect(st.size() == 3 && !st[0].second && st[1].second && !st[2].second, "faked missing list");

    // Numbers out of text we did not write never overflow: atoi leaves an
    // out-of-range value undefined.
    expect(parse_line("P4 dl 99999999999999999999999999 x").percent == 100, "an absurd percentage is 100");
    expect(parse_line("P4 pm pkg 18446744073709551616 y").percent == 100, "...for a package too");
    expect(parse_line("P4 dl abc").percent == -1, "no number is no progress, not zero");
    expect(parse_line("P4 dl -5 x").percent == -1, "a negative one is no progress either");
    expect(parse_manifest("version=1\nsha256=" + std::string(64, 'a') + "\nsize_kb=99999999999999999999999\n").size_kb == 100000000L,
           "an absurd size stops at the limit");
    expect(parse_manifest("version=1\nsha256=" + std::string(64, 'a') + "\nsize_kb=-4\n").size_kb == 0, "a negative size is zero");
    expect(compare_versions("99999999999999999999999999:1.0-1", "1:1.0-1") > 0, "an absurd epoch still compares, as the larger");

    // Three megabytes of failure text froze the card for 90 s.
    {
        const Event big = parse_line("P4 fail apt " + std::string(3000000, 'X'));
        expect(big.kind == Event::Kind::Fail && big.word == "apt" && big.text.size() <= 256, "a failure's text is cut to what a screen shows");
        const Event word = parse_line("P4 pm " + std::string(3000000, 'Y'));
        expect(word.kind == Event::Kind::Package && word.word.size() <= 96, "a package name is cut too");
        std::string many = "P4 missing";
        for (int i = 0; i < 500; ++i) many += " p" + std::to_string(i);
        expect(parse_line(many).list.size() <= 64, "a list of missing packages stops at 64");
        expect(explain_failure("apt", big.text).advice.size() <= 260, "...so the advice drawn from it is short");
    }

    std::printf("\n%s\n", failures ? "FAILURES" : "all passed");
    return failures ? 1 : 0;
}
