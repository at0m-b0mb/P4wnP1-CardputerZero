#pragma once

#include <cstdint>
#include <string>

// Is a computer actually on the other end of the USB cable?
//
// Payloads type into whatever enumerated the gadget. If nothing did, the
// engine still accepts a job and reports it started, and the operator sees
// "running" while nothing types anywhere. The Cardputer Zero has one USB
// controller behind a HOST/DEVICE switch: on HOST it drives its own hub and
// USB Ethernet and can never be a keyboard, which is easy to miss.
//
// The UDC state alone cannot answer it on this board. The CM0's dwc2 has no
// VBUS sense on the gadget port, so pulling the cable is never reported as a
// disconnect, and the 6.18 dwc2 driver never moves the state to "suspended"
// either: /sys/class/udc/*/state keeps saying "configured" with nothing on
// the other end (measured on the device, 2026-12-06). What does change, the
// instant the cable goes, is the controller's own Device Status register:
// DSTS.SUSPSTS is set once the bus has been idle for 3 ms and start-of-frame
// packets stop. That register is read from the dwc2 debugfs "state" file,
// which Raspberry Pi OS opens to the sudo group (raspberrypi-sys-mods:
// "d! /sys/kernel/debug 0750 root sudo").
namespace service {

enum class UsbLink {
    Connected,    // enumerated, and the computer is talking to it now
    Silent,       // enumerated earlier, but the bus has gone quiet: the cable
                  // was pulled or the computer is asleep. Without VBUS sense
                  // this board cannot tell which, so it never claims either.
    Unconfirmed,  // enumerated, but the bus could not be read to confirm it
    NoHost,       // device mode, but nothing has enumerated it
    HostMode,     // the controller is acting as a USB host
    Unknown,      // no device controller to ask
};

// What the controller's status register says about the bus.
enum class UsbBus {
    Unknown,    // the register could not be read
    Active,     // frames are arriving: a computer is driving the bus
    Suspended,  // no traffic for 3 ms or more
};

// udc_state: /sys/class/udc/*/state ("configured", "not attached", ...).
// host_has_devices: something hangs off the controller's host root hub.
// bus: DSTS, read only while the UDC says it was enumerated.
UsbLink classify_usb_link(const std::string& udc_state, bool host_has_devices, UsbBus bus);

// Pulls DSTS out of the text of the dwc2 debugfs "state" file
// ("DCFG=0x..., DCTL=0x..., DSTS=0x..." on its first line).
bool parse_dwc2_dsts(const std::string& debugfs_state, std::uint32_t& dsts);
UsbBus usb_bus_from_dsts(std::uint32_t dsts);

UsbLink read_usb_link();

// How often a screen that shows the link re-reads it. The link comes from the
// device's own controller, not the service: a few file reads, no network, so
// it can be read far more often than the service is asked. Waiting for the
// Status page's 5 s service poll is what made a plugged-in computer take
// seconds to show up.
constexpr int kUsbLinkPollMs = 250;

// One short line for a status row.
const char* usb_link_summary(UsbLink link);
// What the operator should do about it; empty when nothing is needed.
const char* usb_link_advice(UsbLink link);

// The Status row: the state when it is fine, the fix when it is not, short
// enough for the value column. The HOST case was a dead end as a bare state:
// "port is in HOST mode" told the operator nothing they could act on.
const char* usb_link_action(UsbLink link);

} // namespace service
