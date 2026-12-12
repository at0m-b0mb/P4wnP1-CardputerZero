/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * A mutation fuzzer for every parser of text the panel did not write: engine
 * replies, the install helper's lines, the engine manifest, version strings,
 * the first-run credentials file. test-hostile.sh builds it with
 * AddressSanitizer and UBSan, so a memory error or undefined behaviour ends
 * the run with a report.
 *
 *   fuzz_parsers <inputs> <seed>
 */
#include "status_parse.h"
#include "catalog.h"
#include "script_names.h"
#include "redact.h"
#include "engine_installer.h"
#include "creds_source.h"
#include "qr.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

static std::mt19937_64 rng;
static const char* kSeeds[] = {
    R"({"enabled":false,"vid":"0x1d6b","use_HID_KEYBOARD":true,"use_RNDIS":true,"ums_settings":{"file":"old.bin","cdrom":false}})",
    R"({"list":[{"name":"usbeth","ipAddress4":"172.16.0.1","mode":"server"},{"name":"wlan0","ipAddress4":"172.24.0.1","mode":"ap"}]})",
    R"({"mode":"AP_UP","ssid":"P4wnP1","channel":6,"currentSettings":{"ap_BSS":{"SSID":"x","PSK":"y"}}})",
    R"({"Name":"set","TriggerActions":[{"id":1,"isActive":true},{"isActive":false}]})",
    R"({"ids":[7,9,2147483647,-1]})", R"({"msgArray":["hello.js","a","b"]})", R"({"msg":"airgap"})",
    R"({"id":7,"source":"// quiet recon of the host\nlayout('us');\nGUI r\n"})",
    "P4 hello", "P4 missing hostapd dnsmasq-base", "P4 step install", "P4 dl 42 Fetching", "P4 pm p4wnp1-aloa 77 Configuring",
    "P4 done 0.9.4-1", "P4 fail offline could not download", "P4 pm  99999999999999999999 x", "P4 dl -5",
    "version=0.9.4-1\nsha256=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nsize_kb=1234\ndepends=hostapd dnsmasq-base\n",
    "1:0.9.4~rc1-1+b2", "0.9.10", "2:1.0-1", "web_user=admin\nweb_pass=p w\nwifi_ssid=s\nwifi_psk=k\nerase=/x\n",
    "192.168.1.20", "AP_UP P4wnP1", "/usr/local/P4wnP1/HIDScripts/hello.js", "uCfr/xI0", "WIFI:T:WPA;S:a;P:b;;", "a;b,c:d\\e\"f",
};
static std::string mutate(std::string s) {
    static const char* tok[] = {"{", "}", "[", "]", "\"", ":", ",", "null", "true", "-", "1e999", "\\u0000", "\\ud800", "\\", "\n", "\r",
        "=", " ", "P4 ", "~", ".", "/", "..", "%s", "999999999999999999999", "-2147483649", "\xff", "\xf0\x9f", "\xc3", "\x01", "#", ";", "//"};
    int rounds = 1 + rng() % 6;
    while (rounds--) {
        switch (rng() % 9) {
            case 0: if (!s.empty()) s.erase(rng() % s.size(), 1 + rng() % 4); break;
            case 1: s.insert(rng() % (s.size() + 1), tok[rng() % (sizeof tok / sizeof *tok)]); break;
            case 2: if (!s.empty()) s[rng() % s.size()] = static_cast<char>(rng()); break;
            case 3: if (!s.empty()) s.resize(rng() % s.size()); break;
            case 4: { size_t a = rng() % (s.size() + 1); s.insert(a, s.substr(rng() % (s.size() + 1), rng() % 40)); break; }
            case 5: s.insert(rng() % (s.size() + 1), std::string(1 + rng() % 300, "A[{\"9 "[rng() % 6])); break;
            case 6: s += kSeeds[rng() % (sizeof kSeeds / sizeof *kSeeds)]; break;
            case 7: if (!s.empty()) { size_t a = rng() % s.size(); s[a] = static_cast<char>(s[a] ^ (1 << (rng() % 8))); } break;
            case 8: s.insert(rng() % (s.size() + 1), 1, '\0'); break;
        }
    }
    return s;
}
static volatile size_t sink;
static void use(const std::string& v) { sink += v.size(); for (char c : v) sink += static_cast<unsigned char>(c); }
static void one(const std::string& in) {
    using namespace service;
    StatusSnapshot snap;
    parse_gadget_settings(in, snap); parse_ethernet_interfaces(in, snap); parse_wifi_state(in, snap);
    parse_trigger_actions(in, snap); parse_running_jobs(in, snap);
    use(usb_summary(snap)); use(interface_ip(snap, "usbeth")); sink += carries_network(snap);
    use(snap.wifi); for (auto& i : snap.interfaces) { use(i.name); use(i.ip); use(i.mode); }
    for (auto& i : parse_string_array(in).items) use(i);
    for (auto& i : parse_msg(in).items) use(i);
    for (int i : parse_job_ids(in).ids) sink += i;
    use(parse_job_label(in)); use(parse_job_label(in, rng() % 40));
    const std::string src = parse_job_source(in); use(src);
    use(first_meaningful_line(in)); use(first_meaningful_line(in, rng() % 5));
    use(script_name_for_source(in, "/usr/local/P4wnP1/HIDScripts")); use(script_name_for_source(src, in));
    use(redact_ip(in)); use(redact_wifi(in)); use(redact_name(in, static_cast<int>(rng() % 9) - 2));
    use(describe_wifi(in)); set_redaction(rng() & 1);
    use(display_ip(in)); use(display_wifi(in)); use(display_name(in, 3)); use(display_ssid(in)); use(display_secret(in));
    const auto ev = engine::parse_line(in); use(ev.word); use(ev.text); sink += ev.percent; for (auto& l : ev.list) use(l);
    const auto b = engine::parse_manifest(in); use(b.version); for (auto& d : b.depends) use(d);
    const std::string half = in.substr(0, in.size() / 2), rest = in.substr(in.size() / 2);
    sink += engine::compare_versions(half, rest); sink += engine::compare_versions(in, in);
    const auto f = engine::explain_failure(half, rest); use(f.headline); use(f.advice);
    sink += static_cast<int>(engine::classify_sudo_error(in, rng() % 3, rng() & 1));
    const auto c = parse_firstrun_creds(in); use(c.web_user); use(c.web_pass); use(c.wifi_psk);
    use(view::wifi_qr_payload(half, rest));
}
int main(int argc, char** argv) {
    const unsigned long iters = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 100000;
    rng.seed(argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1);
    std::vector<std::string> corpus(std::begin(kSeeds), std::end(kSeeds));
    for (unsigned long i = 0; i < iters; ++i) {
        std::string in = mutate(corpus[rng() % corpus.size()]);
        one(in);
        if (rng() % 50 == 0 && corpus.size() < 4000 && in.size() < 4096) corpus.push_back(in);
    }
    std::printf("fuzz: %lu inputs, corpus %zu, no sanitizer report (sink %zu)\n", iters, corpus.size(), (size_t)sink);
    return 0;
}
