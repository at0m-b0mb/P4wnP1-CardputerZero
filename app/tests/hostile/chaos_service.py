#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
#
# A hostile stand-in for the engine, for ../../../test-hostile.sh. It listens
# on 127.0.0.1 only, or on a unix socket. Every reply is chosen at random, from a seed, out of the
# shapes a broken engine -- or whatever else has taken its port -- could send:
# the right shape with hostile contents, the wrong types, and broken
# transport. Nothing here acts on anything it is asked to do.
#
#   chaos_service.py <port | unix:PATH> <seed> [mix|shaped|types|transport|refuse]
import json, random, sys, socket, socketserver, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

UNIX = sys.argv[1][5:] if sys.argv[1].startswith("unix:") else None
PORT = 0 if UNIX else int(sys.argv[1]); SEED = int(sys.argv[2]); MODE = sys.argv[3] if len(sys.argv) > 3 else "mix"
rng = random.Random(SEED)
lock = threading.Lock()
stats = {}

NASTY = [
    "", " ", "\t", "A" * 300, "A" * 5000, "B" * 70000,
    "%s%s%s%n%n%x", "{}{}{0}{:>999999}", "../../../../etc/shadow", "/etc/passwd",
    "a/b", "..", ".", "-rf", "--help", "$(reboot)", "`id`", "; id #", "a\nb", "a\rb",
    "tab\there", "nul\u0000byte", "‮gnp.exe", "﻿bom", "\U0001F4A3" * 40,
    "#ff0000 red#", "\u0001\u0002\u0003\u001b[31m", "中文" * 200, "\ud83d".encode("utf-8", "surrogatepass").decode("utf-8", "replace"),
    "WIFI:T:WPA;S:evil;P:x;;", 'q"uote', "back\\slash", "semi;colon,comma:colon", "é" * 33,
    "use_HID_KEYBOARD", "x" * 31 + "é", "\\", '"', "'",
]
NUMS = [0, -1, 1, 2**31 - 1, 2**31, -2**31 - 1, 2**63 - 1, -2**63, 2**64, 10**30, 0.5, -0.0, 1e308, 999999]

def s(): return rng.choice(NASTY)
def n(): return rng.choice(NUMS)
def any_value(depth=0):
    k = rng.randrange(9)
    if k == 0: return None
    if k == 1: return rng.choice([True, False])
    if k == 2: return n()
    if k == 3: return s()
    if depth > 3: return s()
    if k in (4, 5): return [any_value(depth + 1) for _ in range(rng.randrange(0, 6))]
    return {rng.choice(["msg", "msgArray", "ids", "id", "name", "list", "mode", "ssid", "error", s()[:40]]): any_value(depth + 1)
            for _ in range(rng.randrange(0, 6))}

def names(): 
    k = rng.randrange(6)
    if k == 0: return []
    if k == 1: return [s() for _ in range(rng.randrange(1, 4))]
    if k == 2: return [s() for _ in range(rng.randrange(50, 400))]
    if k == 3: return ["n%05d" % i for i in range(rng.choice([1, 2, 7, 3000, 20000]))]
    if k == 4: return [s(), None, 5, [], {}, s(), True]
    return [s()] * rng.randrange(1, 30)

def shaped(method):
    """The right shape, hostile contents."""
    if method == "GetDeployedGadgetSetting":
        d = {"enabled": rng.choice([True, False, None, "yes", 1]), "vid": s(), "pid": s(), "manufacturer": s(),
             "product": s(), "serial": s(),
             "ums_settings": rng.choice([{"file": s(), "cdrom": rng.choice([True, False, "x", None])}, None, [], s(), {}])}
        for k in ["use_HID_KEYBOARD", "use_HID_MOUSE", "use_HID_RAW", "use_RNDIS", "use_CDC_ECM", "use_SERIAL", "use_UMS"]:
            d[k] = rng.choice([True, False, True, False, None, "true", 1])
        for _ in range(rng.randrange(0, 40)):
            d["use_" + s()[:50]] = True
        return d
    if method == "GetAllDeployedEthernetInterfaceSettings":
        return {"list": rng.choice([None, s(), [{"name": s(), "ipAddress4": s(), "mode": rng.choice([s(), n(), None]),
                 "enabled": any_value(3), "dhcpServerSettings": any_value(2)} for _ in range(rng.choice([0, 1, 3, 500]))]])}
    if method == "GetWiFiState":
        return {"mode": rng.choice(["AP_UP", "STA_CONNECTED", "AP_STARTING", s(), n(), None]), "ssid": rng.choice([s(), None, n()]),
                "channel": n(), "currentSettings": rng.choice([None, s(), {"channel": n(), "ap_BSS": rng.choice(
                    [None, [], {"SSID": rng.choice([s(), n(), None]), "PSK": rng.choice([s(), n(), None])}])}])}
    if method == "GetDeployedTriggerActionSet":
        return {"Name": s(), "TriggerActions": rng.choice([None, s(), [rng.choice([{"id": n(), "isActive": rng.choice([True, False, s()])}, None, s()])
                 for _ in range(rng.choice([0, 3, 2000]))]])}
    if method == "HIDGetRunningScriptJobs":
        return {"ids": rng.choice([None, s(), [n() for _ in range(rng.choice([0, 1, 5, 5000]))], [s(), None, {}], list(range(rng.choice([3, 40, 9000])))])}
    if method == "HIDGetRunningJobState":
        return {"id": n(), "vmId": n(), "source": rng.choice([s(), None, n(), "// " + s() + "\n" + s()]),
                "hasFailed": any_value(3), "resultText": s()}
    if method == "GetStartupMasterTemplate":
        return {"msg": rng.choice([s(), None, n(), []])}
    if method == "GetBluetoothControllerInformation":
        return {"address": rng.choice([s(), "uCfr/xI0", "====", "uCfr", "A", None, n(), "uCfr/xI0" * 500]),
                "is_available": any_value(3), "name": rng.choice([s(), n(), None]),
                "current_settings": rng.choice([None, s(), {"powered": any_value(3), "discoverable": any_value(3), "low_energy": any_value(3)}]),
                "service_network_server_nap": any_value(3)}
    if method.startswith("List"):
        return {"msgArray": rng.choice([names(), names(), names(), None, s(), n(), {}])}
    if method == "HIDRunScriptJob":
        return {"id": n()}
    return rng.choice([{}, {"error": s()}, any_value()])

def raw_for(method):
    """(status, headers, body bytes, behaviour)"""
    mode = MODE if MODE != "mix" else rng.choice(["shaped"] * 6 + ["types"] * 3 + ["transport"] * 2 + ["refuse"])
    if mode == "shaped":
        return 200, {}, json.dumps(shaped(method)).encode(), None
    if mode == "types":
        return 200, {}, json.dumps(any_value()).encode(), None
    if mode == "refuse":
        code = rng.choice([400, 401, 403, 404, 500, 503])
        body = rng.choice([json.dumps({"error": s()}), json.dumps({"error": n()}), json.dumps(any_value()), "<html>" + s(), ""])
        return code, {}, body.encode("utf-8", "replace"), None
    # transport
    k = rng.randrange(12)
    good = json.dumps(shaped(method)).encode()
    if k == 0: return 200, {}, b"", None
    if k == 1: return 200, {}, good[: max(0, len(good) // 2)], None                  # truncated JSON
    if k == 2: return 200, {}, b"[" * rng.choice([1000, 200000, 900000]), None        # deep nesting
    if k == 3: return 200, {}, b'{"msgArray":[' + b'"x",' * 300000 + b'"x"]}', None   # > 1 MB cap
    if k == 4: return 200, {}, b"\xff\xfe\x00\x80garbage\x00\x00", None
    if k == 5: return 200, {}, b'{"msg":"\xc3\x28 \xf0\x90"}', None                   # invalid UTF-8 in a string
    if k == 6: return 302, {"Location": "http://127.0.0.1:%d/api/v1/rpc/Shutdown" % (PORT or 8000)}, b"", None
    if k == 7: return 200, {}, good, "short-length"                                   # lies about Content-Length
    if k == 8: return 200, {}, good, "hangup"                                         # headers then nothing
    if k == 9: return 200, {}, b'{"Name":"' + b"N" * 200000 + b'"}', None
    if k == 10: return 200, {}, b'{"a":1e999999, "ids":[1e999], "id": 1E+9999999999}', None
    return 200, {}, b'{"msg":"\\ud800", "msgArray":["\\udfff\\u0000"], "Name":"\\u0000"}', None

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        body = json.dumps(stats).encode() if self.path == "/__stats" else b"{}"
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        ln = int(self.headers.get("Content-Length") or 0)
        if ln: self.rfile.read(ln)
        method = self.path.rsplit("/", 1)[-1]
        with lock:
            stats[method] = stats.get(method, 0) + 1
            code, hdrs, body, how = raw_for(method)
        try:
            self.send_response(code)
            for k, v in hdrs.items(): self.send_header(k, v)
            self.send_header("Content-Type", "application/json")
            if how == "short-length":
                self.send_header("Content-Length", str(len(body) + 4096)); self.end_headers(); self.wfile.write(body); self.wfile.flush()
                self.close_connection = True; return
            self.send_header("Content-Length", str(len(body))); self.end_headers()
            if how == "hangup":
                self.connection.shutdown(socket.SHUT_RDWR); self.close_connection = True; return
            self.wfile.write(body)
        except Exception:
            self.close_connection = True

class UnixServer(ThreadingHTTPServer):
    address_family = socket.AF_UNIX
    def server_bind(self):
        socketserver.TCPServer.server_bind(self); self.server_name = "localhost"; self.server_port = 0
    def get_request(self):
        request, _ = self.socket.accept()
        return request, ("unix", 0)

srv = UnixServer(UNIX, H) if UNIX else ThreadingHTTPServer(("127.0.0.1", PORT), H)
srv.daemon_threads = True
print("chaos ready", UNIX or PORT, SEED, MODE, flush=True)
srv.serve_forever()
