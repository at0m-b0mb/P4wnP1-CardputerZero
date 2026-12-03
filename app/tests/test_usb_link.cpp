// USB link classification, from the states a dwc2 UDC reports.
#include "../src/service/usb_link.h"

#include <cstdio>
#include <cstring>

using service::UsbLink;
using service::classify_usb_link;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    expect(classify_usb_link("configured", false) == UsbLink::Connected, "configured is connected");
    expect(classify_usb_link("suspended", false) == UsbLink::Connected,
           "suspended (computer asleep) still counts as connected");
    expect(classify_usb_link("configured", true) == UsbLink::Connected,
           "an enumerated gadget wins over stale host-side entries");
    // What a Cardputer Zero with its switch on HOST actually reports.
    expect(classify_usb_link("not attached", true) == UsbLink::HostMode,
           "not attached + devices on the host hub is HOST mode");
    expect(classify_usb_link("not attached", false) == UsbLink::NoHost,
           "not attached with an empty host hub is no computer");
    expect(classify_usb_link("default", false) == UsbLink::NoHost,
           "mid-enumeration is not yet connected");
    expect(classify_usb_link("", false) == UsbLink::Unknown, "no UDC is unknown");
    expect(std::strlen(service::usb_link_advice(UsbLink::HostMode)) > 0, "HOST mode says what to do");
    expect(std::strlen(service::usb_link_advice(UsbLink::Connected)) == 0, "connected needs no advice");

    std::printf("\n%s\n", failures ? "USB LINK FAILURES" : "ALL USB LINK CHECKS PASS");
    return failures ? 1 : 0;
}
