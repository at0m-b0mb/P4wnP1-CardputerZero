#pragma once

#include <string>

// Is a computer actually on the other end of the USB cable?
//
// Payloads type into whatever enumerated the gadget. If nothing did, the
// engine still accepts a job and reports it started, and the operator sees
// "running" while nothing types anywhere. The Cardputer Zero has one USB
// controller behind a HOST/DEVICE switch: on HOST it drives its own hub and
// USB Ethernet and can never be a keyboard, which is easy to miss.
namespace service {

enum class UsbLink {
    Connected,  // the gadget is enumerated by a computer
    NoHost,     // device mode, but nothing has enumerated it
    HostMode,   // the controller is acting as a USB host
    Unknown,    // no device controller to ask
};

// udc_state: /sys/class/udc/*/state ("configured", "not attached", ...).
// host_has_devices: something hangs off the controller's host root hub.
UsbLink classify_usb_link(const std::string& udc_state, bool host_has_devices);

UsbLink read_usb_link();

// One short line for a status row.
const char* usb_link_summary(UsbLink link);
// What the operator should do about it; empty when nothing is needed.
const char* usb_link_advice(UsbLink link);

// The Status row: the state when it is fine, the fix when it is not, short
// enough for the value column. The HOST case was a dead end as a bare state:
// "port is in HOST mode" told the operator nothing they could act on.
const char* usb_link_action(UsbLink link);

} // namespace service
