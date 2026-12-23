/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "rpc_client.h"
#include "json_safe.h"

#include "dev_env.h"
#include "script_names.h"
#include "socket_trust.h"

#include <curl/curl.h>

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

#include <sys/socket.h>

namespace service {
namespace {

// The largest answer the engine gives is a few KB; a megabyte is generous.
// Without a cap, whatever listens on :8000 while the engine restarts could
// stream until the board ran out of memory. Returning short aborts the call.
constexpr std::size_t kMaxResponseBytes = 1024 * 1024;

// The engine's tokens are 64 hex characters.
constexpr std::size_t kMaxTokenBytes = 512;

std::size_t collect(void* data, std::size_t size, std::size_t count, void* user) {
    auto* out = static_cast<std::string*>(user);
    const std::size_t total = size * count;
    if (out->size() + total > kMaxResponseBytes) {
        return 0;
    }
    out->append(static_cast<char*>(data), total);
    return total;
}

// The connection to the engine's socket, made by us rather than by libcurl so
// that the peer can be checked before libcurl writes a request -- and with it
// the token -- into it.
struct SocketDial {
    std::string path;
    uid_t engine_uid = 0;
    std::string why;  // set when the connection was refused
};

// libcurl asks for a socket; it is given one that is already connected and
// already checked, or none.
curl_socket_t open_checked(void* user, curlsocktype, struct curl_sockaddr* address) {
    auto* dial = static_cast<SocketDial*>(user);
    if (!address || address->family != AF_UNIX) {
        // Only ever the unix socket. Anything else would be a connection
        // nobody has checked.
        dial->why = "the engine socket was not used";
        return CURL_SOCKET_BAD;
    }
    const int fd = connect_to_peer(dial->path, dial->engine_uid, dial->why);
    return fd < 0 ? CURL_SOCKET_BAD : static_cast<curl_socket_t>(fd);
}

int already_connected(void*, curl_socket_t, curlsocktype) {
    return CURL_SOCKOPT_ALREADY_CONNECTED;
}

std::string trimmed(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

} // namespace

std::string bluetooth_address_text(const std::string& encoded) {
    // Standard and URL-safe alphabets both, padding optional: whichever the
    // bridge chooses, a 6-byte address is 8 characters.
    const auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string bytes;
    unsigned int acc = 0;
    int bits = 0;
    bool ok = !encoded.empty();
    for (const char c : encoded) {
        if (c == '=') {
            break;
        }
        const int v = value(c);
        if (v < 0) {
            ok = false;
            break;
        }
        acc = (acc << 6) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    if (!ok || bytes.size() != 6) {
        return encoded;  // not a 6-byte address: show what came, not a guess
    }
    std::string text;
    char part[4];
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        std::snprintf(part, sizeof(part), "%s%02X", i ? ":" : "",
                      static_cast<unsigned char>(bytes[i]));
        text += part;
    }
    return text;
}

RpcClient::RpcClient(EngineEndpoint endpoint, std::string token_path)
    : endpoint_(std::move(endpoint)), token_path_(std::move(token_path)) {
    while (!endpoint_.base_url.empty() && endpoint_.base_url.back() == '/') {
        endpoint_.base_url.pop_back();
    }
}

namespace {

EngineEndpoint unchecked_url(std::string base_url) {
    EngineEndpoint endpoint;
    endpoint.link = EngineLink::Legacy;
    endpoint.base_url = std::move(base_url);
    return endpoint;
}

} // namespace

RpcClient::RpcClient(std::string base_url, std::string token_path)
    : RpcClient(unchecked_url(std::move(base_url)), std::move(token_path)) {}

std::string RpcClient::bearer_token() {
    if (!token_.empty()) {
        return token_;
    }
    std::ifstream file(token_path_);
    if (!file) {
        // Not an error worth reporting on its own: the service may simply not
        // be running yet, and the call that follows will say so properly.
        return {};
    }
    // A token is one short line. Read no more than that: the path can be
    // pointed at anything (a FIFO, /dev/zero), and whatever is in the file
    // goes into a request header, where a line break would start a second
    // header of the file's choosing.
    char buffer[kMaxTokenBytes + 1];
    file.read(buffer, sizeof(buffer));
    const std::string text = trimmed(std::string(buffer, static_cast<std::size_t>(file.gcount())));
    if (text.size() > kMaxTokenBytes) {
        return {};
    }
    for (const unsigned char c : text) {
        if (c < 0x20 || c == 0x7f) {
            return {};
        }
    }
    token_ = text;
    return token_;
}

RpcResult RpcClient::call(const std::string& method, const std::string& json_body) {
    RpcResult result;

    // A socket was expected and no trustworthy one is there. Nothing is
    // opened and the token is not even read: there is nobody to give it to.
    if (endpoint_.link == EngineLink::Refused) {
        result.error = endpoint_.why.empty() ? "the engine is not running" : endpoint_.why;
        return result;
    }

    SocketDial dial;
    if (endpoint_.link == EngineLink::Socket) {
        // The path was the engine's when the endpoint was made. Look again:
        // a client can outlive an engine. And never fall back from here --
        // a socket that has gone is the engine being down, which is when the
        // port can be somebody else's.
        const SocketTrust trust = verify_engine_socket(endpoint_.socket_path, endpoint_.engine_uid);
        if (!trust.ok) {
            result.error = trust.present ? trust.why : "the engine is not running";
            return result;
        }
        dial.path = endpoint_.socket_path;
        dial.engine_uid = endpoint_.engine_uid;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        result.error = "curl unavailable";
        return result;
    }

    const std::string url = endpoint_.base_url + "/api/v1/rpc/" + method;
    const std::string token = bearer_token();

    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    if (!token.empty()) {
        const std::string auth = "Authorization: Bearer " + token;
        headers = curl_slist_append(headers, auth.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(json_body.size()));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result.body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms_);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, timeout_ms_);
    // The service is on this device. Following a redirect off it would mean
    // sending the bearer token somewhere we did not intend.
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    // Never through a proxy: http_proxy/ALL_PROXY in the session would
    // otherwise carry the bearer token off the device. And plain HTTP only.
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_PROXY, "");
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http");
#endif
    if (endpoint_.link == EngineLink::Socket) {
        // The host in the URL is a placeholder; this is where it goes. The
        // socket is opened by open_checked, which hands libcurl a connection
        // only once the kernel has named the engine's account as its peer.
        // libcurl writes the request, token included, after that and not before.
        curl_easy_setopt(curl, CURLOPT_UNIX_SOCKET_PATH, dial.path.c_str());
        curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, open_checked);
        curl_easy_setopt(curl, CURLOPT_OPENSOCKETDATA, &dial);
        curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, already_connected);
    }

    const CURLcode code = curl_easy_perform(curl);
    if (code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.http_status);
        result.ok = result.http_status >= 200 && result.http_status < 300;
        if (!result.ok && result.http_status == 401) {
            // The cached token went stale: drop it so the next call re-reads.
            token_.clear();
        }
    }
    else {
        result.error = curl_easy_strerror(code);
        // Connected, sent, then nothing: an empty reply, a reset while
        // reading, a cut-off body, or silence after the connection was made.
        curl_off_t connect_us = 0;
        curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME_T, &connect_us);
        result.dropped = code == CURLE_GOT_NOTHING || code == CURLE_RECV_ERROR ||
                         code == CURLE_PARTIAL_FILE ||
                         (code == CURLE_OPERATION_TIMEDOUT && connect_us > 0);
        if (!dial.why.empty()) {
            // Refused before anything was sent: say why, in our words rather
            // than libcurl's "couldn't connect".
            result.error = dial.why;
            result.dropped = false;
        }
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return result;
}

DeployOutcome RpcClient::deploy_gadget(const std::vector<std::string>& enabled_keys,
                                       const UmsDisk* disk) {
    DeployOutcome outcome;

    // Read first. The gadget message is not ours to reconstruct.
    const RpcResult current = call("GetDeployedGadgetSetting");
    if (!current.ok) {
        outcome.error = current.error.empty() ? "the service refused to report the gadget"
                                              : "no service: " + current.error;
        return outcome;
    }

    nlohmann::json gs = parse_reply(current.body);
    if (gs.is_discarded() || !gs.is_object()) {
        outcome.error = "the service sent a gadget setting we cannot read";
        return outcome;
    }

    // Every known toggle is written explicitly, so the deployed composition is
    // exactly what was ticked rather than what was ticked plus whatever was
    // already on.
    for (const auto& [key, label] : usb_toggle_table()) {
        (void)label;
        gs[key] = false;
    }
    for (const auto& key : enabled_keys) {
        gs[key] = true;
    }

    // See the header: this is forced, not carried.
    gs["enabled"] = true;

    // The disk is chosen on the Cable page, so it is written, not carried --
    // but only when mass storage is actually going out with this deploy.
    if (disk) {
        bool ums = false;
        for (const auto& key : enabled_keys) {
            ums = ums || key == "use_UMS";
        }
        if (ums) {
            gs["ums_settings"] = {{"file", disk->file}, {"cdrom", disk->cdrom}};
        }
    }

    outcome.sent_body = gs.dump();
    const RpcResult deployed = call("DeployGadgetSetting", outcome.sent_body);
    if (!deployed.ok) {
        if (!deployed.error.empty()) {
            outcome.error = "no service: " + deployed.error;
        }
        else if (!deployed.body.empty()) {
            // The service explains refusals in words, including the endpoint
            // overflow. Show its words rather than inventing our own.
            const nlohmann::json err = parse_reply(deployed.body);
            outcome.error = (!err.is_discarded() && err.is_object() && err.contains("error") && err["error"].is_string())
                                ? clip_text(err["error"].get<std::string>())
                                : "the service refused the deploy";
        }
        else {
            outcome.error = "the service refused the deploy";
        }
        return outcome;
    }

    outcome.ok = true;
    return outcome;
}

// Where the service keeps stored payloads. It has to be spelled out because
// the list and run RPCs disagree about what a payload is called.
constexpr const char* kHidScriptDir = "/usr/local/P4wnP1/HIDScripts";

const char* hidscript_dir() {
    // The simulator has no /usr/local/P4wnP1, so a dev build may point the
    // Inspector at a local folder of sample payloads. dev_getenv compiles to
    // nullptr on the device, so this cannot redirect a read there.
    const char* override_dir = dev_getenv("P4WNP1_HIDSCRIPT_DIR");
    return (override_dir && *override_dir) ? override_dir : kHidScriptDir;
}

std::vector<std::string> RpcClient::list_payloads() {
    std::vector<std::string> names;
    const RpcResult r = call("ListStoredHIDScripts");
    if (!r.ok) {
        return names;
    }
    const nlohmann::json doc = parse_reply(r.body);
    if (doc.is_discarded() || !doc.is_object()) {
        return names;
    }
    const auto arr = doc.find("msgArray");
    if (arr == doc.end() || !arr->is_array()) {
        return names;
    }
    for (const auto& entry : *arr) {
        if (!entry.is_string() || names.size() >= kMaxListItems) {
            continue;
        }
        // A stored script is a file in one directory, so its name is a file
        // name: not too long to be one, and no path in it. The name goes back
        // to the engine as the script to run; one that climbs out of the
        // script directory is not listed, so it cannot be picked.
        const auto& name = entry.get_ref<const std::string&>();
        if (usable_name(name) && name.find('/') == std::string::npos &&
            name.find('\0') == std::string::npos) {
            names.push_back(name);
        }
    }
    return names;
}

RunOutcome RpcClient::run_payload(const std::string& bare_name) {
    RunOutcome outcome;
    if (bare_name.empty()) {
        outcome.error = "no payload selected";
        return outcome;
    }

    // The join the service insists on. A bare name here is refused.
    outcome.sent_path = bare_name.front() == '/'
                            ? bare_name
                            : std::string(kHidScriptDir) + "/" + bare_name;

    nlohmann::json body;
    body["scriptPath"] = outcome.sent_path;
    body["timeoutSeconds"] = 0;

    const RpcResult r = call("HIDRunScriptJob", body.dump());
    if (!r.ok) {
        if (!r.error.empty()) {
            outcome.error = "no service: " + r.error;
        }
        else {
            const nlohmann::json err = parse_reply(r.body);
            outcome.error = (!err.is_discarded() && err.is_object() && err.contains("error") && err["error"].is_string())
                                ? clip_text(err["error"].get<std::string>())
                                : "the service refused to run it";
        }
        return outcome;
    }

    const nlohmann::json doc = parse_reply(r.body);
    if (!doc.is_discarded() && doc.is_object()) {
        outcome.job_id = jv(doc, "id", 0);
    }
    outcome.ok = true;
    return outcome;
}

bool RpcClient::cancel_all_jobs() {
    return call("HIDCancelAllScriptJobs").ok;
}

bool RpcClient::reachable() {
    return call("GetDeployedGadgetSetting").ok;
}

StatusSnapshot RpcClient::fetch_status() {
    StatusSnapshot snapshot;

    // Each read stands alone. A device whose Wi-Fi subsystem is unavailable --
    // which P4wnP1 reports on some hardware -- should still show its USB and
    // network state rather than a blank screen.
    //
    // But a refusal and silence are different. When nothing answered at all
    // (r.error set), the next four calls would each wait out the same
    // timeout: a wedged engine cost ~6 s of frozen UI on every 5 s poll.
    using Parser = bool (*)(const std::string&, StatusSnapshot&);
    static const std::pair<const char*, Parser> kReads[] = {
        {"GetDeployedGadgetSetting", parse_gadget_settings},
        {"GetAllDeployedEthernetInterfaceSettings", parse_ethernet_interfaces},
        {"GetWiFiState", parse_wifi_state},
        {"GetDeployedTriggerActionSet", parse_trigger_actions},
        {"HIDGetRunningScriptJobs", parse_running_jobs},
    };
    for (const auto& [method, parse] : kReads) {
        const RpcResult r = call(method);
        if (!r.error.empty()) {
            break;
        }
        if (r.ok) {
            parse(r.body, snapshot);
        }
    }

    return snapshot;
}

// ---------------------------------------------------------------------------
// Shared refusal handling
// ---------------------------------------------------------------------------

ActionOutcome RpcClient::outcome_of(const RpcResult& result, const char* fallback) {
    ActionOutcome out;
    if (result.ok) {
        out.ok = true;
        return out;
    }
    if (!result.error.empty()) {
        // Nothing answered at all. Said plainly, because "no service" and
        // "the service said no" are different problems with different fixes.
        out.error = "no service: " + result.error;
        return out;
    }
    const nlohmann::json err = parse_reply(result.body);
    if (!err.is_discarded() && err.is_object()) {
        const auto field = err.find("error");
        if (field != err.end() && field->is_string() && !field->get<std::string>().empty()) {
            out.error = clip_text(field->get<std::string>());
            return out;
        }
    }
    out.error = fallback;
    return out;
}

ActionOutcome RpcClient::msg_action(const std::string& method,
                                    const std::string& name,
                                    const char* fallback) {
    if (name.empty()) {
        ActionOutcome out;
        out.error = "nothing selected";
        return out;
    }
    nlohmann::json body;
    body["msg"] = name;
    return outcome_of(call(method, body.dump()), fallback);
}

// ---------------------------------------------------------------------------
// Loadouts
// ---------------------------------------------------------------------------

Listing RpcClient::list_loadouts() {
    const RpcResult r = call("ListStoredMasterTemplate");
    if (!r.ok) {
        return {};  // ok stays false: no answer is not an empty shelf
    }
    return parse_string_array(r.body);
}

Listing RpcClient::startup_loadout() {
    const RpcResult r = call("GetStartupMasterTemplate");
    if (!r.ok) {
        return {};
    }
    return parse_msg(r.body);
}

ActionOutcome RpcClient::deploy_loadout(const std::string& name) {
    return msg_action("DeployStoredMasterTemplate", name, "the service refused the loadout");
}

ActionOutcome RpcClient::set_startup_loadout(const std::string& name) {
    return msg_action("SetStartupMasterTemplate", name, "the service would not set it");
}

ActionOutcome RpcClient::clear_startup_loadout() {
    nlohmann::json body;
    body["msg"] = "";
    return outcome_of(call("SetStartupMasterTemplate", body.dump()),
                      "the service would not clear it");
}

ActionOutcome RpcClient::delete_loadout(const std::string& name) {
    return msg_action("DeleteStoredMasterTemplate", name, "the service would not delete it");
}

// ---------------------------------------------------------------------------
// Jobs
// ---------------------------------------------------------------------------

JobIds RpcClient::running_job_ids() {
    const RpcResult r = call("HIDGetRunningScriptJobs");
    if (!r.ok) {
        return {};
    }
    return parse_job_ids(r.body);
}

std::string RpcClient::job_label(int id) {
    nlohmann::json body;
    body["id"] = id;
    const RpcResult r = call("HIDGetRunningJobState", body.dump());
    if (!r.ok) {
        return {};
    }
    // The file it came from, when it came from a stored file: "cosmouse.js"
    // tells the operator what is running; its first line of code does not.
    const std::string name = script_name_for_source(parse_job_source(r.body), kHidScriptDir);
    return name.empty() ? parse_job_label(r.body) : name;
}

// ---------------------------------------------------------------------------
// The device itself
// ---------------------------------------------------------------------------

namespace {

ActionOutcome power_outcome(const RpcResult& result, ActionOutcome refused) {
    if (!result.ok && result.dropped) {
        ActionOutcome out;
        out.ok = true;
        out.unconfirmed = true;
        return out;
    }
    return refused;
}

} // namespace

ActionOutcome RpcClient::reboot() {
    const RpcResult r = call("Reboot");
    return power_outcome(r, outcome_of(r, "the service would not reboot"));
}

ActionOutcome RpcClient::shutdown() {
    const RpcResult r = call("Shutdown");
    return power_outcome(r, outcome_of(r, "the service would not shut down"));
}

ActionOutcome RpcClient::set_led_blink(int count) {
    nlohmann::json body;
    body["blink_count"] = count;
    return outcome_of(call("SetLEDSettings", body.dump()), "the service would not set the LED");
}

// ---------------------------------------------------------------------------
// Wi-Fi / Network page
// ---------------------------------------------------------------------------

RpcClient::WifiInfo RpcClient::fetch_wifi_info() {
    WifiInfo info;

    const RpcResult r = call("GetWiFiState");
    if (!r.ok) {
        return info;  // ok stays false -- caller shows "unknown", not empty.
    }

    const nlohmann::json doc = parse_reply(r.body);
    if (doc.is_discarded() || !doc.is_object()) {
        return info;
    }

    // Top-level `mode` is the live radio state. It is a STRING on this RPC
    // (the engine encodes the enum as its name here), unlike the deploy
    // path which takes an integer. "AP_UP" / "AP_STARTING" counts as armed.
    if (auto it = doc.find("mode"); it != doc.end() && it->is_string()) {
        info.current_mode = clip_text(it->get<std::string>(), 32);
        info.ap_active = info.current_mode.rfind("AP", 0) == 0;
    }

    // Whatever the radio is on RIGHT NOW. For STA_CONNECTED this is the
    // joined network's SSID; for AP_UP this is the AP's own SSID.
    if (auto it = doc.find("ssid"); it != doc.end() && it->is_string()) {
        info.current_ssid = clip_text(it->get<std::string>(), 64);
    }

    if (auto it = doc.find("channel"); it != doc.end() && it->is_number_integer()) {
        info.channel = it->get<int>();
    }

    // The stored AP creds live under currentSettings.ap_BSS -- these are
    // what WOULD be broadcast if AP mode is armed, regardless of what the
    // radio is currently doing. Exposing them lets the Network page build
    // a WPA QR before the operator even switches modes.
    if (auto cs = doc.find("currentSettings"); cs != doc.end() && cs->is_object()) {
        if (auto ap = cs->find("ap_BSS"); ap != cs->end() && ap->is_object()) {
            // These two become the join QR and the key shown beside it, so
            // they are taken whole or not at all: 802.11 allows an SSID 32
            // bytes and a WPA2 key 63 characters (64 as hex). Anything longer
            // is not a network a phone could join, and a shortened key would
            // be a wrong key shown as the right one.
            if (auto s = ap->find("SSID"); s != ap->end() && s->is_string() &&
                s->get_ref<const std::string&>().size() <= 32) {
                info.ap_ssid = s->get<std::string>();
            }
            if (auto p = ap->find("PSK"); p != ap->end() && p->is_string() &&
                p->get_ref<const std::string&>().size() <= 64) {
                info.ap_psk = p->get<std::string>();
            }
        }
        if (auto c = cs->find("channel"); c != cs->end() && c->is_number_integer()) {
            info.channel = c->get<int>();
        }
    }

    info.ok = true;
    return info;
}

Listing RpcClient::list_wifi_templates() {
    const RpcResult r = call("ListStoredWifiSettings");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

ActionOutcome RpcClient::deploy_wifi_template(const std::string& name) {
    return msg_action("DeployStoredWifiSettings", name,
                      "the service refused the Wi-Fi template");
}

ActionOutcome RpcClient::delete_wifi_template(const std::string& name) {
    return msg_action("DeleteStoredWifiSettings", name,
                      "the service would not delete it");
}

// ---------------------------------------------------------------------------
// Bluetooth
// ---------------------------------------------------------------------------

RpcClient::BluetoothInfo RpcClient::fetch_bluetooth_info() {
    BluetoothInfo info;

    const RpcResult r = call("GetBluetoothControllerInformation");
    if (!r.ok) {
        return info;
    }

    const nlohmann::json doc = parse_reply(r.body);
    if (doc.is_discarded() || !doc.is_object()) {
        return info;
    }

    info.available = jv(doc, "is_available", false);
    info.name = jv(doc, "name", std::string{});

    // `address` is proto bytes, which the engine's JSON bridge (protojson)
    // sends as base64: "uCfr/xI0" rather than B8:27:EB:FF:12:34. Shown raw it
    // was meaningless; decoded it is the address an operator pairs against.
    // The engine has already put the bytes in display order (btmgmt reverses
    // the kernel's little-endian form).
    if (auto it = doc.find("address"); it != doc.end() && it->is_string()) {
        info.address_hex = clip_text(bluetooth_address_text(it->get_ref<const std::string&>()), 32);
    }

    if (auto cs = doc.find("current_settings"); cs != doc.end() && cs->is_object()) {
        info.powered      = jv(*cs, "powered", false);
        info.discoverable = jv(*cs, "discoverable", false);
        info.low_energy   = jv(*cs, "low_energy", false);
    }

    info.nap = jv(doc, "service_network_server_nap", false);

    info.ok = true;
    return info;
}

Listing RpcClient::list_bluetooth_stored() {
    const RpcResult r = call("ListStoredBluetoothSettings");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

ActionOutcome RpcClient::deploy_bluetooth_stored(const std::string& name) {
    return msg_action("DeployStoredBluetoothSettings", name,
                      "the service refused the Bluetooth config");
}

ActionOutcome RpcClient::delete_bluetooth_stored(const std::string& name) {
    return msg_action("DeleteStoredBluetoothSettings", name,
                      "the service would not delete it");
}

// ---------------------------------------------------------------------------
// DB backup / restore
// ---------------------------------------------------------------------------

Listing RpcClient::list_db_backups() {
    const RpcResult r = call("ListStoredDBBackups");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

ActionOutcome RpcClient::db_backup(const std::string& name) {
    return msg_action("DBBackup", name, "the service would not back up");
}

ActionOutcome RpcClient::db_restore(const std::string& name) {
    return msg_action("DBRestore", name, "the service would not restore");
}

// ---------------------------------------------------------------------------
// Stored USB settings
// ---------------------------------------------------------------------------

Listing RpcClient::list_ums_images(bool cdrom) {
    const RpcResult r = call(cdrom ? "ListUmsImageCdrom" : "ListUmsImageFlashdrive");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

bool RpcClient::deployed_functions(std::vector<std::string>& on) {
    const RpcResult r = call("GetDeployedGadgetSetting");
    if (!r.ok) {
        return false;
    }
    const nlohmann::json gs = parse_reply(r.body);
    if (gs.is_discarded() || !gs.is_object()) {
        return false;
    }
    on.clear();
    for (auto it = gs.begin(); it != gs.end(); ++it) {
        // The engine has seven of these; a key longer than any of them, or
        // the hundredth, is not one.
        if (it.key().rfind("use_", 0) == 0 && it.key().size() <= 64 && on.size() < 64 &&
            it->is_boolean() && it->get<bool>()) {
            on.push_back(it.key());
        }
    }
    return true;
}

bool RpcClient::deployed_ums(UmsDisk& disk) {
    const RpcResult r = call("GetDeployedGadgetSetting");
    if (!r.ok) {
        return false;
    }
    const nlohmann::json gs = parse_reply(r.body);
    if (gs.is_discarded() || !gs.is_object()) {
        return false;
    }
    disk = UmsDisk{};
    const auto it = gs.find("ums_settings");
    if (it != gs.end() && it->is_object()) {
        // An image name, sent back on the next deploy: whole or not at all.
        if (it->contains("file") && (*it)["file"].is_string() &&
            (*it)["file"].get_ref<const std::string&>().size() <= kMaxNameBytes) {
            disk.file = (*it)["file"].get<std::string>();
        }
        if (it->contains("cdrom") && (*it)["cdrom"].is_boolean()) {
            disk.cdrom = (*it)["cdrom"].get<bool>();
        }
    }
    return true;
}

Listing RpcClient::list_stored_usb_settings() {
    const RpcResult r = call("ListStoredUSBSettings");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

ActionOutcome RpcClient::deploy_stored_usb_settings(const std::string& name) {
    return msg_action("DeployStoredUSBSettings", name,
                      "the service would not deploy the USB settings");
}

// ---------------------------------------------------------------------------
// Stored Ethernet interface settings
// ---------------------------------------------------------------------------

Listing RpcClient::list_stored_ethernet_settings() {
    const RpcResult r = call("ListStoredEthernetInterfaceSettings");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

ActionOutcome RpcClient::deploy_stored_ethernet_settings(const std::string& name) {
    return msg_action("DeployStoredEthernetInterfaceSettings", name,
                      "the service would not deploy the ethernet settings");
}

ActionOutcome RpcClient::delete_stored_ethernet_settings(const std::string& name) {
    return msg_action("DeleteStoredEthernetInterfaceSettings", name,
                      "the service would not delete the ethernet settings");
}

// ---------------------------------------------------------------------------
// Bash scripts
// ---------------------------------------------------------------------------

Listing RpcClient::list_bash_scripts() {
    const RpcResult r = call("ListStoredBashScripts");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

// ---------------------------------------------------------------------------
// Stored trigger-action sets
// ---------------------------------------------------------------------------

Listing RpcClient::list_stored_trigger_action_sets() {
    const RpcResult r = call("ListStoredTriggerActionSets");
    if (!r.ok) {
        return {};
    }
    return parse_string_array(r.body);
}

RpcClient::DeployedTAS RpcClient::fetch_deployed_trigger_action_set() {
    const RpcResult r = call("GetDeployedTriggerActionSet");
    DeployedTAS tas;
    if (!r.ok) {
        return tas;
    }
    tas.ok = true;

    // Parse "Name" field
    const auto name_key = r.body.find("\"Name\"");
    if (name_key != std::string::npos) {
        const auto q1 = r.body.find('"', name_key + 6);
        if (q1 != std::string::npos) {
            const auto q2 = r.body.find('"', q1 + 1);
            if (q2 != std::string::npos) {
                // Compared with the stored names, so whole or not at all.
                if (q2 - q1 - 1 <= kMaxNameBytes) {
                    tas.name = r.body.substr(q1 + 1, q2 - q1 - 1);
                }
            }
        }
    }

    // Count TriggerActions array elements by counting "id" keys
    std::string::size_type pos = 0;
    while ((pos = r.body.find("\"id\"", pos)) != std::string::npos) {
        ++tas.trigger_count;
        pos += 4;
    }

    // Count active triggers
    pos = 0;
    while ((pos = r.body.find("\"isActive\":true", pos)) != std::string::npos) {
        ++tas.active_count;
        pos += 15;
    }

    return tas;
}

ActionOutcome RpcClient::deploy_stored_trigger_action_sets(const std::string& name) {
    return msg_action("DeployStoredTriggerActionSets", name,
                      "the service would not deploy the trigger set");
}

ActionOutcome RpcClient::delete_stored_trigger_action_sets(const std::string& name) {
    return msg_action("DeleteStoredTriggerActionSets", name,
                      "the service would not delete the trigger set");
}

} // namespace service
