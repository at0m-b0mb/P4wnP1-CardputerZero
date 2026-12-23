/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The thin edge: HTTP to the P4wnP1 service. Everything that interprets what
 * comes back lives in status_parse, which is testable without a socket.
 *
 *   POST {base}/api/v1/rpc/{Method}   Authorization: Bearer <token>
 *
 * The token is the service's own local credential, written to
 * /run/p4wnp1/local.token -- the same mechanism its CLI and OLED client use,
 * so the panel needs no credential of its own and stores none.
 *
 * WHERE THE REQUEST GOES is not this file's decision: engine_endpoint.h makes
 * it. When that says "the engine's socket", the request travels over the unix
 * socket and the token is written only after the kernel has said root is on
 * the other end. When it says "refused", nothing is opened and nothing is
 * sent, the token least of all.
 */

#pragma once

#include "catalog.h"
#include "engine_endpoint.h"
#include "status_parse.h"

#include <string>
#include <vector>

namespace service {

// One mass-storage medium: an image name and whether it is presented as a
// CD-ROM (read-only optical) rather than a writable flash drive.
struct UmsDisk {
    std::string file;
    bool cdrom = false;
};

struct DeployOutcome {
    bool ok = false;
    std::string error;       // why not, in words the screen can show
    std::string sent_body;   // what was actually deployed, for the test to inspect
};

struct RunOutcome {
    bool ok = false;
    int job_id = 0;
    std::string error;
    std::string sent_path;  // the absolute path we actually asked for
};

// An action either happened or it did not, and when it did not the operator
// is told in the service's own words rather than ours. We do not know the
// device's reasons better than it does.
struct ActionOutcome {
    bool ok = false;
    std::string error;
    // Power calls only: ok, but taken as done because the line went down
    // mid-call rather than because an answer said so (see reboot()).
    bool unconfirmed = false;
};

struct RpcResult {
    bool ok = false;
    long http_status = 0;
    std::string body;
    std::string error;  // transport-level failure, empty when the server answered
    // The request was sent on a live connection and then no complete answer
    // came back: the server took it and the line went down. Distinct from
    // "could not connect", where nothing was listening at all.
    bool dropped = false;
};

// A Bluetooth address as the engine sends it (proto bytes, base64 in JSON)
// in the form people read: "AA:BB:CC:DD:EE:FF". Anything that does not decode
// to exactly six bytes is returned unchanged.
std::string bluetooth_address_text(const std::string& encoded);

class RpcClient {
public:
    // What the panel uses: service::engine_endpoint() decides where.
    RpcClient(EngineEndpoint endpoint, std::string token_path);

    // A URL, taken as given and checked by nothing. The host tests point this
    // at their stand-in; no screen uses it.
    RpcClient(std::string base_url, std::string token_path);

    // One unary call. A non-2xx answer is still "the server answered": ok is
    // false but http_status says why, which the caller distinguishes from a
    // service that is not running at all.
    RpcResult call(const std::string& method, const std::string& json_body = "null");

    // The five reads the Status screen needs. Each failure leaves its own
    // *_ok flag clear rather than failing the whole snapshot, so a device with
    // no Wi-Fi subsystem still reports its USB state. A TRANSPORT failure
    // (nothing answered) stops the snapshot there: the rest would only time
    // out the same way, one after another, on the UI thread.
    StatusSnapshot fetch_status();

    // True when the service answered the cheapest call we have.
    bool reachable();

    // Deploy a USB composition.
    //
    // Read-modify-write, never build-from-scratch: the gadget message carries
    // vendor and product IDs, the serial and more besides, and a message built
    // only from the toggles would silently reset all of it.
    //
    // And "enabled" is forced true rather than carried over.
    // GetDeployedGadgetSetting reports what is in configfs RIGHT NOW, not the
    // stored intent, so when the gadget is torn down -- which every service
    // start does, and every failed deploy leaves behind -- that read comes
    // back enabled:false. Carrying it faithfully means ticking every function,
    // deploying, being told it worked, and building another disabled gadget:
    // the one screen whose job is to bring USB back could not, and said
    // nothing about why. Learned the hard way upstream; not re-learning it.
    //
    // enabled_keys are the toggle keys to switch on; every other known toggle
    // is switched off, so the deployed composition is exactly what was ticked.
    //
    // `disk`, when given and use_UMS is among enabled_keys, is the image the
    // mass-storage drive presents: a BARE name from list_ums_images (the
    // engine refuses paths) or "" for an empty drive. Without it the deployed
    // gadget's own ums_settings are carried, as every other field is.
    DeployOutcome deploy_gadget(const std::vector<std::string>& enabled_keys,
                                const UmsDisk* disk = nullptr);

    // Mass-storage images the engine would accept, by bare name: flash-drive
    // images (.img/.bin) or CD-ROM images (.iso).
    Listing list_ums_images(bool cdrom);

    // The disk the deployed gadget presents. False when the service could not
    // be read; `disk.file` is "" for an empty drive.
    bool deployed_ums(UmsDisk& disk);

    // The use_* toggles that are ON in the deployed gadget. False when the
    // service could not be read.
    bool deployed_functions(std::vector<std::string>& on);

    // Stored payloads, by bare name.
    //
    // ListStoredHIDScripts returns bare names ("recon.js") while
    // HIDRunScriptJob demands an ABSOLUTE path and rejects anything else with
    // "HIDScript path rejected: path must be absolute". Feeding one straight
    // into the other is the obvious thing to do and is wrong; run_payload
    // does the joining so no caller has to know.
    std::vector<std::string> list_payloads();

    // Start one. Returns the job id, or 0 with an error set. The call returns
    // as soon as the job starts, so the timeout covers the start and never
    // the script itself.
    RunOutcome run_payload(const std::string& bare_name);

    // Stop everything that is running.
    bool cancel_all_jobs();

    // --- loadouts: P4wnP1 calls them master templates --------------------
    //
    // One stored bundle of USB, network, Bluetooth and reflex settings.
    // Deploying one changes several subsystems at once, which is exactly why
    // the screen confirms before it does.
    Listing list_loadouts();

    // Which loadout the service applies at boot. ok with nothing in it means
    // none is set, which is an ordinary state and not a fault.
    Listing startup_loadout();

    ActionOutcome deploy_loadout(const std::string& name);
    ActionOutcome set_startup_loadout(const std::string& name);
    // No loadout at boot. The engine stores the name as given, and an empty
    // one fails the boot-time lookup exactly as an unset one does, so the
    // service falls back to its startup script either way. A separate call
    // rather than set_startup_loadout(""), which refuses an empty name so a
    // blank selection can never reach the wire by accident.
    ActionOutcome clear_startup_loadout();
    ActionOutcome delete_loadout(const std::string& name);

    // --- jobs -------------------------------------------------------------
    //
    // Ids only: the service has no RPC that reports what a job was started
    // from. Cheap, so the Status poll can call it every few seconds.
    JobIds running_job_ids();

    // One label, costing one call, so the Jobs screen asks only for the rows
    // it can actually show. Empty when there is nothing usable to show, and
    // the screen then falls back to the id rather than inventing a name.
    std::string job_label(int id);

    // --- the device itself -------------------------------------------------
    //
    // Reboot and shutdown end the session that is running the panel. Both are
    // confirmed on screen before they are called; neither is undoable.
    //
    // The engine cancels its own servers the moment it takes either call, so
    // the reply usually never arrives: the connection drops. That is what
    // success looks like here, and it is returned as ok with `unconfirmed`
    // set. A refusal, or nothing listening, is still an error. The caller
    // must still notice if the device does not go down (system_screen.cpp).
    ActionOutcome reboot();
    ActionOutcome shutdown();

    // Blink the device LED, which is how you find which board on the bench is
    // this one. Harmless, so it is not confirmed.
    ActionOutcome set_led_blink(int count);

    // --- Wi-Fi / Network page --------------------------------------------
    //
    // The Network page is modelled on the upstream P4wnP1 web console's
    // Wi-Fi tab: it shows what the radio is doing right now, lists the
    // Wi-Fi configurations stored on the device, and lets the operator
    // switch between them. When the deployed config is an AP, it also
    // shows the SSID+PSK and a WPA QR so a phone joins by scanning.
    struct WifiInfo {
        bool ok = false;
        std::string current_mode;   // engine's own word ("AP_UP", "STA_CONNECTED", ...)
        std::string current_ssid;   // whatever the radio is currently on
        std::string ap_ssid;        // what WOULD be broadcast if armed as AP
        std::string ap_psk;         // the PSK that pairs with it
        int channel = 6;
        bool ap_active = false;     // true iff current_mode begins with "AP"
    };
    WifiInfo fetch_wifi_info();

    // The stored Wi-Fi templates ("ws_"-prefixed in the engine's datastore).
    // These are WHAT the Network page lists -- separate from the master
    // templates on the Loadouts page, which bundle USB + Wi-Fi + reflex
    // state.
    Listing list_wifi_templates();

    // Apply a stored template by name. The engine reads the stored
    // WiFiSettings and deploys it, so this is one call and survives a
    // reboot. Returns the service's own refusal in words on failure.
    ActionOutcome deploy_wifi_template(const std::string& name);

    // Delete a stored template. Guarded on the UI side with a confirm band;
    // the RPC itself is immediate and cannot be undone.
    ActionOutcome delete_wifi_template(const std::string& name);

    // --- Bluetooth / page 8 ------------------------------------------------
    //
    // The engine's BT subsystem: a controller (the radio hardware), stored
    // configurations (naming a bundle of controller + agent settings), and
    // the ability to deploy or delete them. The panel cannot build a new BT
    // config from scratch -- that is the web console's job -- but it can list
    // and switch between stored ones on the go.
    struct BluetoothInfo {
        bool ok = false;
        bool available = false;     // is_available from the controller
        bool powered = false;
        bool discoverable = false;
        bool low_energy = false;
        bool nap = false;           // network access point role
        std::string name;           // human name the controller advertises
        std::string address_hex;    // "AA:BB:CC:DD:EE:FF"
    };
    BluetoothInfo fetch_bluetooth_info();

    Listing list_bluetooth_stored();
    ActionOutcome deploy_bluetooth_stored(const std::string& name);
    ActionOutcome delete_bluetooth_stored(const std::string& name);

    // --- DB backup / restore (System page) ---------------------------------
    //
    // The service's own datastore. A backup is a name, and the service writes
    // the dump; a restore replaces the live data. Both are confirmed on screen.
    Listing list_db_backups();
    ActionOutcome db_backup(const std::string& name);
    ActionOutcome db_restore(const std::string& name);

    // --- Stored USB settings -------------------------------------------------
    Listing list_stored_usb_settings();
    ActionOutcome deploy_stored_usb_settings(const std::string& name);

    // --- Stored Ethernet interface settings -----------------------------------
    Listing list_stored_ethernet_settings();
    ActionOutcome deploy_stored_ethernet_settings(const std::string& name);
    ActionOutcome delete_stored_ethernet_settings(const std::string& name);

    // --- Bash scripts (informational) --------------------------------------
    Listing list_bash_scripts();

    // --- Trigger-action sets -----------------------------------------------
    Listing list_stored_trigger_action_sets();

    struct DeployedTAS {
        bool ok = false;
        std::string name;
        int trigger_count = 0;
        int active_count = 0;
    };
    DeployedTAS fetch_deployed_trigger_action_set();

    ActionOutcome deploy_stored_trigger_action_sets(const std::string& name);
    ActionOutcome delete_stored_trigger_action_sets(const std::string& name);

    const EngineEndpoint& endpoint() const { return endpoint_; }
    void set_timeout_ms(long ms) { timeout_ms_ = ms; }

private:
    std::string bearer_token();

    // The service's own wording for a refusal, falling back to `fallback`
    // when the reply carried none. A transport failure is reported as such,
    // because "no service" and "the service said no" call for different
    // actions by the operator.
    ActionOutcome outcome_of(const RpcResult& result, const char* fallback);

    // POST a {"msg": name} action and report what happened.
    ActionOutcome msg_action(const std::string& method,
                             const std::string& name,
                             const char* fallback);

    EngineEndpoint endpoint_;
    std::string token_path_;
    std::string token_;
    long timeout_ms_ = 2000;
};

// The directory the engine keeps stored payloads in, from its single
// definition, so the Inspector can read a script off disk by bare name without
// re-spelling the path.
const char* hidscript_dir();

} // namespace service
