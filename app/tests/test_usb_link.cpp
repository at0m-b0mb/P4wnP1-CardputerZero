// USB link classification, from the states a dwc2 UDC reports and the
// controller's own Device Status register.
#include "../src/service/usb_link.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using service::UsbBus;
using service::UsbLink;
using service::classify_usb_link;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

// The first lines of /sys/kernel/debug/usb/3f980000.usb/state, read on the
// CardputerZero on 2026-12-06 while a Mac was attached and then unplugged.
static const char* kAttached =
    "DCFG=0x00040010, DCTL=0x00000000, DSTS=0x00304900\n"
    "DIEPMSK=0x0000000f, DOEPMASK=0x0000000f\n"
    "GINTMSK=0xd0bc3cc4, GINTSTS=0x04008028\n";
static const char* kUnplugged = "DCFG=0x00040010, DCTL=0x00000000, DSTS=0x003eb701\n";

int main() {
    // --- the bug: the UDC keeps "configured" after the cable is pulled -----
    // Measured on the device: /sys/class/udc/3f980000.usb/state stayed
    // "configured" with nothing attached, so the Status page said "computer
    // connected" until the panel was restarted. The bus decides now.
    expect(classify_usb_link("configured", false, UsbBus::Active) == UsbLink::Connected,
           "configured + frames arriving is connected");
    expect(classify_usb_link("configured", false, UsbBus::Suspended) == UsbLink::Silent,
           "configured + a silent bus is NOT connected (cable pulled, or computer asleep)");
    expect(classify_usb_link("configured", false, UsbBus::Unknown) == UsbLink::Unconfirmed,
           "configured with an unreadable bus is never reported as connected");
    expect(classify_usb_link("suspended", false, UsbBus::Suspended) == UsbLink::Silent,
           "a UDC that does report suspended is not connected either");
    expect(classify_usb_link("suspended", false, UsbBus::Unknown) == UsbLink::Unconfirmed,
           "...and is unconfirmed when the bus cannot be read");
    expect(classify_usb_link("configured", true, UsbBus::Active) == UsbLink::Connected,
           "an enumerated, live gadget wins over stale host-side entries");

    // --- states that never involve the bus ---------------------------------
    // What a Cardputer Zero with USB-SW on HUB actually reports.
    expect(classify_usb_link("not attached", true, UsbBus::Unknown) == UsbLink::HostMode,
           "not attached + devices on the host hub is HUB (host) mode");
    expect(classify_usb_link("not attached", false, UsbBus::Unknown) == UsbLink::NoHost,
           "not attached with an empty host hub is no computer");
    expect(classify_usb_link("not attached", false, UsbBus::Active) == UsbLink::NoHost,
           "a bus reading never turns a non-enumerated gadget into a computer");
    expect(classify_usb_link("default", false, UsbBus::Unknown) == UsbLink::NoHost,
           "mid-enumeration is not yet connected");
    expect(classify_usb_link("", false, UsbBus::Unknown) == UsbLink::Unknown, "no UDC is unknown");

    // --- reading the register ------------------------------------------------
    std::uint32_t dsts = 0;
    expect(service::parse_dwc2_dsts(kAttached, dsts) && dsts == 0x00304900u,
           "DSTS parses from the real debugfs text");
    expect(service::usb_bus_from_dsts(dsts) == UsbBus::Active, "the attached reading is an active bus");
    expect(service::parse_dwc2_dsts(kUnplugged, dsts) && dsts == 0x003eb701u,
           "DSTS parses from the unplugged reading");
    expect(service::usb_bus_from_dsts(dsts) == UsbBus::Suspended, "the unplugged reading is a suspended bus");
    expect(service::usb_bus_from_dsts(0x00000001u) == UsbBus::Suspended, "SUSPSTS alone means suspended");
    expect(service::usb_bus_from_dsts(0x003eb700u) == UsbBus::Active,
           "a frozen frame number with SUSPSTS clear still follows SUSPSTS");
    expect(service::parse_dwc2_dsts("DSTS=0X1", dsts) == false, "the key is matched exactly");
    expect(service::parse_dwc2_dsts("DCFG=0x00040010, DCTL=0x00000000", dsts) == false, "no DSTS, no reading");
    expect(service::parse_dwc2_dsts("DSTS=0x", dsts) == false, "no digits, no reading");
    expect(service::parse_dwc2_dsts("DSTS=0xzz", dsts) == false, "non-hex, no reading");
    expect(service::parse_dwc2_dsts("DSTS=0x123456789", dsts) == false, "wider than 32 bits is refused");
    expect(service::parse_dwc2_dsts("DSTS=0xFFFFFFFF", dsts) && dsts == 0xFFFFFFFFu, "upper-case hex parses");
    expect(service::parse_dwc2_dsts("", dsts) == false, "an empty file is no reading");

    // --- what the operator reads ----------------------------------------------
    expect(std::strlen(service::usb_link_advice(UsbLink::HostMode)) > 0, "HUB mode says what to do");
    expect(std::strlen(service::usb_link_advice(UsbLink::Connected)) == 0, "connected needs no advice");
    // Slave mode only reaches the CM0 through the right-side USB-C. Advice
    // that never names the port sent the operator back to the left one.
    expect(std::strstr(service::usb_link_advice(UsbLink::HostMode), "RIGHT") != nullptr, "HUB advice names the right port");
    expect(std::strstr(service::usb_link_advice(UsbLink::HostMode), "USB-SW") != nullptr, "...and the switch");
    expect(std::strstr(service::usb_link_advice(UsbLink::NoHost), "RIGHT") != nullptr, "no-computer advice names the port");
    expect(std::strstr(service::usb_link_advice(UsbLink::Silent), "RIGHT") != nullptr, "silent-bus advice names the port");
    expect(std::strstr(service::usb_link_advice(UsbLink::Silent), "Wake") != nullptr, "...and the sleeping computer");
    expect(std::strstr(service::usb_link_action(UsbLink::HostMode), "USB-SW") != nullptr, "the Status row says what to do");
    // The board cannot tell a pulled cable from a sleeping computer, so the
    // words must not pick one.
    expect(std::strstr(service::usb_link_action(UsbLink::Silent), "unplugged") != nullptr &&
               std::strstr(service::usb_link_action(UsbLink::Silent), "asleep") != nullptr,
           "a silent bus names both causes");
    expect(std::strstr(service::usb_link_action(UsbLink::Unconfirmed), "connected") != nullptr &&
               std::strstr(service::usb_link_action(UsbLink::Unconfirmed), "confirm") != nullptr,
           "an unreadable bus says it cannot confirm");
    for (UsbLink link : {UsbLink::Connected, UsbLink::Silent, UsbLink::Unconfirmed, UsbLink::NoHost,
                         UsbLink::HostMode, UsbLink::Unknown}) {
        char what[96];
        std::snprintf(what, sizeof(what), "state %d: row <= 32, advice <= 56, header <= 24",
                      static_cast<int>(link));
        expect(std::strlen(service::usb_link_action(link)) <= 32 &&
                   std::strlen(service::usb_link_advice(link)) <= 56 &&
                   std::strlen(service::usb_link_summary(link)) <= 24,
               what);
    }

    std::printf("\n%s\n", failures ? "USB LINK FAILURES" : "ALL USB LINK CHECKS PASS");
    return failures ? 1 : 0;
}
