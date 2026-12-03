#include "usb_link.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace service {

UsbLink classify_usb_link(const std::string& udc_state, bool host_has_devices) {
    // "suspended" is a configured link whose computer went to sleep: the
    // keyboard is still enumerated and keystrokes wake it.
    if (udc_state == "configured" || udc_state == "suspended") {
        return UsbLink::Connected;
    }
    if (host_has_devices) {
        return UsbLink::HostMode;
    }
    if (udc_state.empty()) {
        return UsbLink::Unknown;
    }
    return UsbLink::NoHost;
}

namespace {

std::string read_first_udc_state() {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/udc", ec)) {
        std::ifstream in(entry.path() / "state");
        std::string state;
        std::getline(in, state);
        while (!state.empty() && std::isspace(static_cast<unsigned char>(state.back()))) {
            state.pop_back();
        }
        if (!state.empty()) {
            return state;
        }
    }
    return {};
}

// A device on a host root hub shows up as "<bus>-<port>" (e.g. "1-1").
bool host_root_hub_has_devices() {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/bus/usb/devices", ec)) {
        const std::string name = entry.path().filename().string();
        const auto dash = name.find('-');
        if (dash != std::string::npos && dash > 0 && name.find(':') == std::string::npos &&
            std::isdigit(static_cast<unsigned char>(name[0]))) {
            return true;
        }
    }
    return false;
}

} // namespace

UsbLink read_usb_link() {
    return classify_usb_link(read_first_udc_state(), host_root_hub_has_devices());
}

const char* usb_link_summary(UsbLink link) {
    switch (link) {
        case UsbLink::Connected: return "computer connected";
        case UsbLink::NoHost:    return "no computer connected";
        case UsbLink::HostMode:  return "port is in HOST mode";
        case UsbLink::Unknown:
        default:                 return "unknown";
    }
}

const char* usb_link_advice(UsbLink link) {
    switch (link) {
        case UsbLink::NoHost:
            return "Plug the USB-C into the target computer.";
        case UsbLink::HostMode:
            return "Slide the USB switch off HOST, then plug into the target.";
        case UsbLink::Unknown:
            return "This board has no USB device controller to check.";
        case UsbLink::Connected:
        default:
            return "";
    }
}

} // namespace service
