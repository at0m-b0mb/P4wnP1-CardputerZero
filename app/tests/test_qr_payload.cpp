// WPA QR join payload.
#include "../src/view/qr.h"

#include <cstdio>

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    using view::wifi_qr_payload;

    expect(wifi_qr_payload("Net", "pass") == "WIFI:T:WPA;S:Net;P:pass;;",
           "plain ssid/psk");
    // The ZXing spec reserves \ ; , : " -- each must be backslash-escaped.
    expect(wifi_qr_payload("a;b", "c,d") == "WIFI:T:WPA;S:a\\;b;P:c\\,d;;",
           "semicolon and comma escaped");
    expect(wifi_qr_payload("a:b", "c\"d") == "WIFI:T:WPA;S:a\\:b;P:c\\\"d;;",
           "colon and quote escaped");
    expect(wifi_qr_payload("a\\b", "x") == "WIFI:T:WPA;S:a\\\\b;P:x;;",
           "backslash escaped");
    expect(wifi_qr_payload("", "") == "WIFI:T:WPA;S:;P:;;",
           "empty fields still produce a well-formed envelope");

    std::printf("\n%s\n", failures ? "QR PAYLOAD FAILURES" : "ALL QR PAYLOAD CHECKS PASS");
    return failures ? 1 : 0;
}
