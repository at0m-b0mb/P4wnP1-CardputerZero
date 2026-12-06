#include "usb_link.h"
#include "dev_env.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace service {

namespace {

// DSTS bit 0: the core has seen 3 ms of bus idle (USB suspend). It is set the
// moment a pulled cable stops the start-of-frame packets, and cleared by the
// reset a computer sends when it is plugged back in.
constexpr std::uint32_t kDstsSuspended = 1u << 0;

int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

UsbLink classify_usb_link(const std::string& udc_state, bool host_has_devices, UsbBus bus) {
    // The UDC remembers that a computer enumerated the gadget; only the bus
    // says whether it is still there. "suspended" is for UDC drivers that do
    // report it (the dwc2 here never does); it gets the same question.
    if (udc_state == "configured" || udc_state == "suspended") {
        switch (bus) {
            case UsbBus::Active:    return UsbLink::Connected;
            case UsbBus::Suspended: return UsbLink::Silent;
            case UsbBus::Unknown:
            default:                return UsbLink::Unconfirmed;
        }
    }
    if (host_has_devices) {
        return UsbLink::HostMode;
    }
    if (udc_state.empty()) {
        return UsbLink::Unknown;
    }
    return UsbLink::NoHost;
}

bool parse_dwc2_dsts(const std::string& debugfs_state, std::uint32_t& dsts) {
    static const std::string kKey = "DSTS=0x";
    const auto at = debugfs_state.find(kKey);
    if (at == std::string::npos) {
        return false;
    }
    std::uint32_t value = 0;
    int digits = 0;
    for (std::size_t i = at + kKey.size(); i < debugfs_state.size(); ++i) {
        const int nibble = hex_digit(debugfs_state[i]);
        if (nibble < 0) {
            break;
        }
        if (++digits > 8) {
            return false;  // wider than the 32-bit register: not what we think it is
        }
        value = (value << 4) | static_cast<std::uint32_t>(nibble);
    }
    if (digits == 0) {
        return false;
    }
    dsts = value;
    return true;
}

UsbBus usb_bus_from_dsts(std::uint32_t dsts) {
    return (dsts & kDstsSuspended) ? UsbBus::Suspended : UsbBus::Active;
}

namespace {

struct UdcReading {
    std::string name;   // e.g. "3f980000.usb"
    std::string state;  // e.g. "configured"
};

UdcReading read_first_udc() {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/udc", ec)) {
        std::ifstream in(entry.path() / "state");
        std::string state;
        std::getline(in, state);
        while (!state.empty() && std::isspace(static_cast<unsigned char>(state.back()))) {
            state.pop_back();
        }
        if (!state.empty()) {
            return {entry.path().filename().string(), state};
        }
    }
    return {};
}

// DSTS from the dwc2 debugfs "state" file. Read only while the UDC says the
// gadget was enumerated, so the controller is in device mode: device-mode
// registers read in host mode raise a mode-mismatch warning in the kernel log.
UsbBus read_usb_bus(const std::string& udc) {
    if (udc.empty() || udc.find('/') != std::string::npos || udc.find("..") != std::string::npos) {
        return UsbBus::Unknown;
    }
    // Newer kernels put the dwc2 directory under debugfs's usb/, older ones
    // at the top.
    for (const char* root : {"/sys/kernel/debug/usb/", "/sys/kernel/debug/"}) {
        std::ifstream in(std::string(root) + udc + "/state");
        if (!in) {
            continue;
        }
        std::string first_line;
        std::getline(in, first_line);
        std::uint32_t dsts = 0;
        if (parse_dwc2_dsts(first_line, dsts)) {
            return usb_bus_from_dsts(dsts);
        }
    }
    return UsbBus::Unknown;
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

// The desktop simulator has no USB controller. P4WNP1_USB_LINK picks a state
// so every message can be looked at; the device build ignores it.
bool simulated_link(UsbLink& link) {
    const char* v = dev_getenv("P4WNP1_USB_LINK");
    if (!v) {
        return false;
    }
    const std::string s(v);
    if (s == "connected")        { link = UsbLink::Connected; }
    else if (s == "silent")      { link = UsbLink::Silent; }
    else if (s == "unconfirmed") { link = UsbLink::Unconfirmed; }
    else if (s == "nohost")      { link = UsbLink::NoHost; }
    else if (s == "hub")         { link = UsbLink::HostMode; }
    else                         { return false; }
    return true;
}

} // namespace

UsbLink read_usb_link() {
    UsbLink simulated = UsbLink::Unknown;
    if (simulated_link(simulated)) {
        return simulated;
    }
    const UdcReading udc = read_first_udc();
    const bool enumerated = udc.state == "configured" || udc.state == "suspended";
    const UsbBus bus = enumerated ? read_usb_bus(udc.name) : UsbBus::Unknown;
    return classify_usb_link(udc.state, host_root_hub_has_devices(), bus);
}

const char* usb_link_summary(UsbLink link) {
    switch (link) {
        case UsbLink::Connected:   return "computer connected";
        case UsbLink::Silent:      return "unplugged or asleep";
        case UsbLink::Unconfirmed: return "can't confirm computer";
        case UsbLink::NoHost:      return "no computer connected";
        case UsbLink::HostMode:    return "USB-SW is on HUB";
        case UsbLink::Unknown:
        default:                   return "USB link unknown";
    }
}

const char* usb_link_advice(UsbLink link) {
    switch (link) {
        case UsbLink::NoHost:
            // Only the RIGHT-side USB-C reaches the CM0 with USB-SW on USB (CM0); the
            // left one hangs off the internal hub (M5Stack CardputerZero docs).
            return "Plug the target into the RIGHT USB-C (a data cable).";
        case UsbLink::Silent:
            return "Wake the computer, or plug it into the RIGHT USB-C.";
        case UsbLink::Unconfirmed:
            return "The panel can't read the bus; check the cable by eye.";
        case UsbLink::HostMode:
            return "Slide USB-SW left; cable in the RIGHT USB-C.";
        case UsbLink::Unknown:
            return "This board has no USB device controller to check.";
        case UsbLink::Connected:
        default:
            return "";
    }
}

const char* usb_link_action(UsbLink link) {
    switch (link) {
        case UsbLink::Connected:   return "computer connected";
        case UsbLink::Silent:      return "unplugged, or computer asleep";
        case UsbLink::Unconfirmed: return "was connected, can't confirm";
        case UsbLink::NoHost:      return "plug target into right USB-C";
        case UsbLink::HostMode:    return "slide USB-SW left, right USB-C";
        case UsbLink::Unknown:
        default:                   return "USB link unknown";
    }
}

} // namespace service
