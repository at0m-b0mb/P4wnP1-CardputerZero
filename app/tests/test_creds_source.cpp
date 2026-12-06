// First-run credential handoff parsing.
#include "../src/service/creds_source.h"

#include <cstdio>
#include <cstdlib>
#include <string>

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

    {
        // pending_firstrun_creds: the walkthrough comes back while an admin
        // password is waiting to be seen, and only then. A wifi-only copy is
        // not "pending": there is no one-time secret in it.
        const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        // A marker path that does not exist, so a real acknowledgement in the
        // developer's own $HOME cannot change the answers below.
        setenv("P4WNP1_FIRSTRUN_ACK", (dir + "/p4wnp1-creds-test-no-ack").c_str(), 1);
        const std::string with_pass = dir + "/p4wnp1-creds-test-pass";
        const std::string wifi_only = dir + "/p4wnp1-creds-test-wifi";
        std::FILE* f = std::fopen(with_pass.c_str(), "w");
        std::fputs("web_user=admin\nweb_pass=s3cret\n", f);
        std::fclose(f);
        f = std::fopen(wifi_only.c_str(), "w");
        std::fputs("wifi_psk=justwifi\n", f);
        std::fclose(f);
        expect(service::pending_firstrun_creds(with_pass), "a handed-down admin password is pending");
        expect(!service::pending_firstrun_creds(wifi_only), "a wifi-only copy is not pending");
        expect(!service::pending_firstrun_creds(dir + "/p4wnp1-creds-test-absent"),
               "no copy (acknowledged, or never handed down) is not pending");
        std::remove(with_pass.c_str());
        std::remove(wifi_only.c_str());
    }

    {
        // The acknowledgement writes the marker FIRST and leaves the per-user
        // copy for the root helper, which shreds it (panel-handoff.sh). An
        // unlink here used to leave the helper nothing to shred.
        const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        const std::string copy = dir + "/p4wnp1-creds-test-ack-copy";
        const std::string ack = dir + "/p4wnp1-creds-test-ack-marker";
        std::remove(ack.c_str());
        std::FILE* f = std::fopen(copy.c_str(), "w");
        std::fputs("web_user=admin\nweb_pass=s3cret\n", f);
        std::fclose(f);
        setenv("P4WNP1_FIRSTRUN_CREDS", copy.c_str(), 1);
        setenv("P4WNP1_FIRSTRUN_ACK", ack.c_str(), 1);

        expect(service::pending_firstrun_creds(copy), "before the ack the password is pending");
        std::string error;
        expect(service::acknowledge_firstrun(&error), "the acknowledgement is written");
        expect(service::firstrun_acknowledged(), "...and the marker is there");
        std::FILE* still = std::fopen(copy.c_str(), "r");
        expect(still != nullptr, "...while the copy is left for the helper to shred");
        if (still) std::fclose(still);
        expect(!service::pending_firstrun_creds(copy),
               "an acknowledged password is not pending, even before the helper runs");

        unsetenv("P4WNP1_FIRSTRUN_CREDS");
        unsetenv("P4WNP1_FIRSTRUN_ACK");
        std::remove(copy.c_str());
        std::remove(ack.c_str());
    }

    std::printf("\n%s\n", failures ? "CREDS SOURCE FAILURES" : "ALL CREDS SOURCE CHECKS PASS");
    return failures ? 1 : 0;
}
