// First-run credential handoff parsing.
#include "../src/service/creds_source.h"

#include <cstdio>

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    using service::parse_firstrun_creds;

    {
        const auto c = parse_firstrun_creds(
            "# read once by the panel, then erased. 0600, root.\n"
            "web_user=admin\n"
            "web_pass=s3cret-pw\n"
            "wifi_ssid=\xF0\x9F\x92\xA5P4wnP1\n"
            "wifi_psk=per-device-key\n"
            "erase=/root/INITIAL_CREDENTIALS.txt\n"
            "erase=/boot/firmware/p4wnp1-credentials.txt\n");
        expect(c.present, "a populated file is present");
        expect(c.web_user == "admin", "web_user parsed");
        expect(c.web_pass == "s3cret-pw", "web_pass parsed");
        expect(c.wifi_psk == "per-device-key", "wifi_psk parsed");
        expect(!c.wifi_ssid.empty(), "wifi_ssid parsed (emoji kept)");
        expect(c.ssh_user.empty() && c.ssh_pass.empty(), "absent ssh fields stay empty");
    }

    {
        // A comment and blank lines only: nothing to show.
        const auto c = parse_firstrun_creds("# nothing here\n\n   \n");
        expect(!c.present, "comments/blanks only is not present");
    }

    {
        // erase= lines must never leak into any credential field.
        const auto c = parse_firstrun_creds("erase=/root/INITIAL_CREDENTIALS.txt\n");
        expect(!c.present, "erase-only handoff carries no creds");
        expect(c.web_pass.empty(), "erase does not populate web_pass");
    }

    {
        // Values keep interior spaces; a '=' in the value survives (split on first).
        const auto c = parse_firstrun_creds("web_pass=a b=c d\nweb_user=admin\n");
        expect(c.web_pass == "a b=c d", "only the first '=' splits; value kept verbatim");
    }

    {
        // Wi-Fi-only handoff (no admin): still present, because the key matters.
        const auto c = parse_firstrun_creds("wifi_psk=justwifi\n");
        expect(c.present, "a wifi-only handoff is present");
    }

    std::printf("\n%s\n", failures ? "CREDS SOURCE FAILURES" : "ALL CREDS SOURCE CHECKS PASS");
    return failures ? 1 : 0;
}
