#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
#
# A stand-in for the P4wnP1 service, answering the five reads the Status screen
# makes with the shapes oled/client.go expects. It exists so the panel's client
# can be exercised without a device, and so the request side is pinned too: it
# rejects anything that is not a POST to /api/v1/rpc/<Method> carrying the
# bearer token, and records what it was asked.
#
#   fake_service.py [port]        on 127.0.0.1, as an engine before 0.9.5 is reached
#   fake_service.py --unix PATH   on a unix socket, as the engine's own socket is
#
# On a socket it runs as whoever started it, so the files are that account's:
# a panel that expects root's (the device) refuses it, and one told to expect
# this account (P4WNP1_ENGINE_UID, tests only) accepts it.

import json
import os
import socket
import socketserver
import stat
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

TOKEN = "test-token-not-a-real-credential"

REPLIES = {
    # Carries more than the toggles -- vendor and product ids, a serial, a
    # name -- precisely so the test can prove a deploy preserves them instead
    # of rebuilding the message from the checkboxes.
    #
    # And "enabled" is False here on purpose: that is what configfs reports
    # once the gadget is torn down, and a client that carries it faithfully
    # deploys another disabled gadget. The test asserts we force it true.
    "GetDeployedGadgetSetting": {
        "enabled": False,
        "vid": "0x1d6b",
        "pid": "0x1337",
        "manufacturer": "at0m-b0mb",
        "product": "P4wnP1 A.L.O.A.",
        "serial": "deadbeef1337",
        "use_HID_KEYBOARD": True,
        "use_HID_MOUSE": False,
        "use_HID_RAW": False,
        "use_RNDIS": True,
        "use_CDC_ECM": False,
        "use_SERIAL": False,
        "use_UMS": False,
        # What the engine stores: a BARE image name. It refuses paths.
        "ums_settings": {"file": "old.bin", "cdrom": False},
    },
    # Bare names, as the engine's listings give them.
    "ListUmsImageFlashdrive": {"msgArray": ["old.bin", "test.bin"]},
    "ListUmsImageCdrom": {"msgArray": ["boot.iso"]},
    "GetAllDeployedEthernetInterfaceSettings": {
        "list": [
            {"name": "usbeth", "ipAddress4": "172.16.0.1", "mode": "server"},
            {"name": "wlan0", "ipAddress4": "172.24.0.1", "mode": "ap"},
        ]
    },
    "GetWiFiState": {"mode": "AP_UP", "ssid": "P4wnP1"},  # the engine's WiFiStateMode name; a real device shows the operator's own SSID here
    "GetDeployedTriggerActionSet": {
        "TriggerActions": [{"isActive": True}, {"isActive": True}, {"isActive": False}]
    },
    "HIDGetRunningScriptJobs": {"ids": [7, 9]},
    # Loadouts are P4wnP1's "master templates": one stored bundle of USB,
    # network, Bluetooth and reflex settings.
    "ListStoredMasterTemplate": {"msgArray": ["office-rig", "airgap", "demo-bench"]},
    "GetStartupMasterTemplate": {"msg": "airgap"},
    "DeployStoredMasterTemplate": {},
    "SetStartupMasterTemplate": {},
    "DeleteStoredMasterTemplate": {},
    "Reboot": {},
    "Shutdown": {},
    "SetLEDSettings": {},
    # Bare names, exactly as the real ListStoredHIDScripts returns them. The
    # run below refuses anything that is not an absolute path, which is what
    # the device does and what makes the trap reproducible here.
    "ListStoredHIDScripts": {"msgArray": [
        "hello.js", "linux_enum.js", "mac_prompt.js", "win_recon.js", "exfil_wifi.js",
    ]},
    "HIDCancelAllScriptJobs": {},
    # Saved setups, bare names as the engine lists them, so the Network and
    # Bluetooth pages show a list rather than "Could not read the saved list".
    "ListStoredWifiSettings": {"msgArray": ["home-sta", "startup", "hotspot-5ghz"]},
    "ListStoredEthernetInterfaceSettings": {"msgArray": ["usb-dhcp", "bteth-nap"]},
    "ListStoredBluetoothSettings": {"msgArray": ["startup", "nap-hidden"]},
    # `address` is proto bytes, so protojson sends it base64-encoded, already
    # in display order: B8:27:EB:FF:12:34.
    "GetBluetoothControllerInformation": {
        "address": "uCfr/xI0",
        "is_available": True,
        "name": "p4wnp1",
        "current_settings": {"powered": True},
    },
}

seen = []
deployed = []          # every gadget message the client sent us
ran = []               # every scriptPath the client asked us to run
acted = []             # every {msg} action: loadout deploy/startup/delete
refuse_deploy = [None] # set to a message to make the next deploy fail
refuse_next = {}       # method -> message, to make one call fail
drop_next = set()      # methods whose next call is read and then hung up on,
                       # as the engine does when it takes Shutdown or Reboot
hostile_next = set()   # methods whose next answer is the right shape with
                       # contents no engine would send (see HOSTILE)
header_names = []      # the header names of the last RPC call
posts = {"posts": 0, "with_authorization": 0}  # every POST, authorised or not:
                       # what a listener the panel must not talk to would count
last_host = [None]     # the Host header of the last RPC call

# What a broken engine, or whatever else is listening on its port, could put
# in a well-formed answer. The panel has to come out of each with something it
# can draw and nothing it would send back to act on.
HOSTILE = {
    "ListStoredHIDScripts": {"msgArray": [
        "good.js", "../../../../etc/cron.d/evil.js", "/etc/passwd", "dir/inner.js",
        "N" * 256, "L" * 70000, 7, None, "also-good.js",
    ]},
    "ListStoredMasterTemplate": {"msgArray": ["kept", "B" * 70000, "C" * 256, "D" * 255]},
    "GetStartupMasterTemplate": {"msg": "S" * 70000},
    "GetWiFiState": {
        "mode": "M" * 70000, "ssid": "S" * 70000, "channel": 6,
        "currentSettings": {"ap_BSS": {"SSID": "A" * 33, "PSK": "P" * 65}},
    },
    "GetBluetoothControllerInformation": {
        "address": "uCfr/xI0" * 5000, "is_available": True, "name": "N" * 70000,
    },
    "GetDeployedGadgetSetting": dict(
        {"use_" + "K" * 70000: True, "ums_settings": {"file": "F" * 70000, "cdrom": False}},
        **{"use_X%d" % i: True for i in range(500)}),
    "GetDeployedTriggerActionSet": {"Name": "T" * 70000, "TriggerActions": []},
    "DeployStoredMasterTemplate": {"error": "E" * 70000},
}

# What each running job's source looks like. The service has no RPC saying
# which FILE a job came from, so a label can only come from the source text --
# job 9 deliberately has no comment header, to exercise the fallback.
JOB_SOURCES = {
    7: "// quiet recon of the host\nlayout('us');\nGUI r\n",
    9: "layout('us');\nSTRING whoami\n",
}

MSG_ACTIONS = (
    "DeployStoredMasterTemplate",
    "SetStartupMasterTemplate",
    "DeleteStoredMasterTemplate",
)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_args):
        pass  # the test prints its own report

    def _send(self, code, payload):
        body = json.dumps(payload).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        # The real service has a discovery endpoint; anything else is a 404,
        # and the panel must never need one.
        if self.path == "/api/v1/rpc":
            self._send(200, {"methods": sorted(REPLIES)})
        elif self.path == "/__seen":
            self._send(200, {"seen": seen})
        elif self.path == "/__deployed":
            self._send(200, {"deployed": deployed})
        elif self.path == "/__ran":
            self._send(200, {"ran": ran})
        elif self.path == "/__acted":
            self._send(200, {"acted": acted})
        elif self.path.startswith("/__drop_method/"):
            drop_next.add(self.path[len("/__drop_method/"):])
            self._send(200, {"ok": True})
        elif self.path.startswith("/__hostile_method/"):
            hostile_next.add(self.path[len("/__hostile_method/"):])
            self._send(200, {"ok": True})
        elif self.path == "/__header_names":
            self._send(200, {"names": header_names})
        elif self.path == "/__posts":
            self._send(200, dict(posts, host=last_host[0]))
        elif self.path.startswith("/__refuse_method/"):
            rest = self.path[len("/__refuse_method/"):]
            method, _, message = rest.partition("/")
            refuse_next[method] = message.replace("%20", " ") or "refused"
            self._send(200, {"ok": True})
        elif self.path.startswith("/__refuse/"):
            refuse_deploy[0] = self.path[len("/__refuse/"):].replace("%20", " ")
            self._send(200, {"ok": True})
        else:
            self._send(404, {"error": "not found"})

    def do_POST(self):
        prefix = "/api/v1/rpc/"
        if not self.path.startswith(prefix):
            self._send(400, {"error": "expected /api/v1/rpc/<MethodName>"})
            return

        header_names[:] = [name.lower() for name in self.headers.keys()]
        posts["posts"] += 1
        if self.headers.get("Authorization"):
            posts["with_authorization"] += 1
        last_host[0] = self.headers.get("Host")
        auth = self.headers.get("Authorization", "")
        if auth != f"Bearer {TOKEN}":
            self._send(401, {"error": "unauthorized"})
            return

        method = self.path[len(prefix):]
        length = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(length)
        seen.append(method)

        if method in refuse_next:
            self._send(400, {"error": refuse_next.pop(method)})
            return

        if method in hostile_next and method in HOSTILE:
            hostile_next.discard(method)
            reply = HOSTILE[method]
            self._send(400 if "error" in reply else 200, reply)
            return

        if method in drop_next:
            # Took the call, then went away without a word: no status line,
            # no body, connection closed.
            drop_next.discard(method)
            self.close_connection = True
            return

        if method == "HIDGetRunningJobState":
            try:
                payload = json.loads(raw.decode() or "null")
            except ValueError:
                payload = None
            job_id = (payload or {}).get("id")
            self._send(200, {"source": JOB_SOURCES.get(job_id, "")})
            return

        if method in MSG_ACTIONS:
            try:
                payload = json.loads(raw.decode() or "null")
            except ValueError:
                payload = None
            acted.append({"method": method, "msg": (payload or {}).get("msg")})
            self._send(200, {})
            return

        if method == "HIDRunScriptJob":
            try:
                payload = json.loads(raw.decode() or "null")
            except ValueError:
                payload = None
            path = (payload or {}).get("scriptPath", "")
            ran.append(path)
            # The device checks this and says exactly this.
            if not path.startswith("/"):
                self._send(400, {"error": "HIDScript path rejected: path must be absolute"})
                return
            self._send(200, {"id": 42})
            return

        if method == "DeployGadgetSetting":
            try:
                deployed.append(json.loads(raw.decode() or "null"))
            except ValueError:
                deployed.append({"__unparseable__": raw.decode(errors="replace")})
            if refuse_deploy[0]:
                message, refuse_deploy[0] = refuse_deploy[0], None
                self._send(400, {"error": message})
                return
            self._send(200, {})
            return

        if method not in REPLIES:
            self._send(404, {"error": f"unknown method {method}"})
            return
        self._send(200, REPLIES[method])


class UnixHTTPServer(HTTPServer):
    address_family = socket.AF_UNIX

    def server_bind(self):
        # HTTPServer.server_bind unpacks (host, port), which a path is not.
        socketserver.TCPServer.server_bind(self)
        self.server_name = "localhost"
        self.server_port = 0

    def get_request(self):
        # A unix peer has no address; the handler expects a pair.
        request, _ = self.socket.accept()
        return request, ("unix", 0)


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--unix":
        path = sys.argv[2]
        # Only ever clear away an old socket of ours, never anything else.
        try:
            if stat.S_ISSOCK(os.lstat(path).st_mode):
                os.unlink(path)
        except FileNotFoundError:
            pass
        server = UnixHTTPServer(path, Handler)
        where = f"unix socket {path}"
    else:
        port = int(sys.argv[1]) if len(sys.argv) > 1 else 8099
        server = HTTPServer(("127.0.0.1", port), Handler)
        where = f"127.0.0.1:{port}"
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"fake P4wnP1 service on {where}", flush=True)
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
