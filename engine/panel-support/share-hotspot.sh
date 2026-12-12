#!/bin/sh
# P4wnP1 internet-sharing hotspot. Shipped by p4wnp1-aloa (the engine) as
# /usr/lib/p4wnp1-aloa/share-hotspot; the panel only starts and stops the unit.
#
# Brings up a SECOND Wi-Fi interface (uap0) as an access point on the same radio
# that wlan0 is already using as a station, and NATs its clients out through
# wlan0. The result: phones that join the hotspot get internet borrowed from the
# Wi-Fi the device is itself connected to -- a travel-router / repeater, not the
# isolated gadget AP the P4wnP1 engine runs.
#
# WHY A SEPARATE INTERFACE, AND WHY IT CAN COEXIST
#
# The CardputerZero has ONE Wi-Fi radio (brcmfmac, BCM43439). That firmware
# supports concurrent AP+STA, but only on a SINGLE channel -- so the AP is
# forced onto whatever channel wlan0 is associated on, read live at bring-up.
# wlan0 keeps its own connection (and this box keeps its SSH/console); uap0 is a
# virtual __ap interface added to the same phy, run by a DEDICATED hostapd and
# dnsmasq so nothing here touches NetworkManager's wlan0 or the engine's wifi.
#
# RADIO FRAGILITY -- WHY THIS SCRIPT IS CAREFUL ABOUT THE VIF LIFECYCLE
#
# Every add/delete of a Wi-Fi vif churns the brcmfmac SDIO firmware, and a rapid
# delete-then-re-add (e.g. a down() immediately followed by an up()) can wedge
# the firmware hard enough to take wlan0 -- and this box's SSH -- down with it.
# Observed on hardware. So:
#   * up() NEVER deletes the vif to "start clean": it reuses an existing __ap
#     uap0 and only (re)starts the daemons on top of it. The vif is created once
#     and torn down only by down() or a reboot.
#   * up() can ARM A BACKSTOP REBOOT before it touches the radio (opt-in via
#     BACKSTOP_SECS / `up <secs>`), and disarms it only once the uplink is
#     confirmed to have survived. If a bring-up wedges the radio, the box
#     self-recovers instead of going dark.
#   * after bring-up, up() re-checks that wlan0 is still associated and tears
#     the AP back down if it is not, rather than leaving a half-wedged radio.
#
# NOT PERSISTENT BY DESIGN
#
# Everything lives under /run and in the runtime network stack: a reboot clears
# it and the box comes back as a plain station. The panel toggles it through the
# p4wnp1_panel-sharehotspot.service unit; this script is just the mechanism.
# The ONE thing that persists is the owner's "Share internet" choice (below).
#
# SHARING ON, OR LOCAL ONLY
#
# By default a phone on the hotspot gets internet through wlan0 (NAT). With
# sharing OFF the hotspot, its DHCP and the console (192.168.44.1:8000 and
# 172.24.0.1:8000) work exactly the same, but nothing is forwarded: no NAT, no
# FORWARD accepts, ip_forward put back to what it was before we touched it, and
# an explicit DROP for anything routed in or out of uap0 (FORWARD's policy is
# ACCEPT, so if something else had ip_forward=1 the phone would otherwise still
# reach the owner's LAN, just un-NATed).
#
# The choice is a FLAG FILE, LOCAL_ONLY_FLAG: present = local only. Why a file
# whose mere EXISTENCE is the setting, written only by root:
#   * the panel is unprivileged and must not gain new root powers. It changes
#     the setting by STARTING one of two fixed oneshot units
#     (p4wnp1_panel-sharehotspot-share / -localonly.service), which polkit lets
#     the sudo group start and nothing more. Those run `sharing on|off` with
#     arguments baked into the unit; nothing the panel writes is ever read here.
#   * root never parses, sources or shell-interprets it: only `[ -e ]`. A
#     key=value file in CONF style would be sourced as root, which is exactly
#     what must not hold panel-influenced bytes.
#   * it lives under /var/lib/p4wnp1 (root 0755), so `status`, running as the
#     panel's user, can read it, it survives reboots, and `apt purge` takes it.
# A change applies to a running hotspot in place (rules only, no radio churn).
#
# WHO RUNS WHAT
#
# `up`, `down` and `sharing` need root (iw, hostapd, iptables) and run only
# from the units.
# The panel runs unprivileged, as the launcher's user; a polkit rule shipped
# beside this script lets the sudo group start and stop that one unit and
# nothing else. `status` needs no privilege and is what the panel calls to read
# the toggle state.
#
# Subcommands: up [backstop_secs] | down | sharing on|off | status
# (status prints key=value)
set -u
# `status` runs as the panel's user, whose PATH has no sbin; iw lives there.
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH

STA_IF=wlan0
AP_IF=uap0
AP_ADDR=192.168.44.1
AP_CIDR=192.168.44.1/24
AP_NET=192.168.44.0/24
DHCP_LO=192.168.44.50
DHCP_HI=192.168.44.150
P4WNP1_CONSOLE_ADDR=172.24.0.1

RUN_DIR=/run/p4wnp1_panel
HOSTAPD_CONF="${RUN_DIR}/sharehotspot-hostapd.conf"
HOSTAPD_PID="${RUN_DIR}/sharehotspot-hostapd.pid"
HOSTAPD_LOG="${RUN_DIR}/sharehotspot-hostapd.log"
DNSMASQ_PID="${RUN_DIR}/sharehotspot-dnsmasq.pid"
DNSMASQ_LEASES="${RUN_DIR}/sharehotspot-dnsmasq.leases"
STATE_FILE="${RUN_DIR}/sharehotspot.state"
# The ip_forward value from before we first set it, so it can be put back
# exactly. Written once per bring-up; /run, so a reboot forgets it (and the
# kernel's own default with it).
FWD_SAVE="${RUN_DIR}/sharehotspot.ip_forward"
LOCK_FILE="${RUN_DIR}/sharehotspot.lock"
# Present = local only (see SHARING ON, OR LOCAL ONLY). Absent = share.
LOCAL_ONLY_FLAG=/var/lib/p4wnp1/sharehotspot.local-only
# Every rule we add carries this comment, so teardown deletes OUR rules and
# never an identical one somebody else put there (xt_comment ships with the
# Raspberry Pi kernel; checked on the device).
RULE_TAG=p4wnp1-sharehotspot

BACKSTOP_UNIT=p4wnp1-sharehotspot-backstop

# SSID/PSK are read from the engine's own AP settings at bring-up (see
# engine_ap_identity), so the onboarding QR joins THIS hotspot. CONF is optional
# and only for overrides; SSID/PSK set there win over the engine's.
CONF=/etc/p4wnp1/sharehotspot.conf
SSID=""
PSK=""
# The engine is asked on its unix socket, never on port 8000. The port is
# unprivileged: while the engine is down any local process can hold it, and
# what it answered here became the name and key root's hostapd broadcast. Only
# root can put a socket in this directory (the engine's service/api_socket.go).
ENGINE_SOCKET=/run/p4wnp1-engine/api.sock
ENGINE_TOKEN=/run/p4wnp1/local.token
# DNS servers handed to clients. We run DHCP-only (no local resolver -- the box
# already has system/engine dnsmasq instances on :53) and let clients resolve
# through the NAT, so these must be reachable upstream. Overridable in CONF.
DNS_SERVERS="1.1.1.1,8.8.8.8"
# Default backstop window (seconds) a bring-up self-recovers within if the radio
# wedges. 0 disables. `up <secs>` or BACKSTOP_SECS in the environment overrides.
BACKSTOP_SECS="${BACKSTOP_SECS:-0}"
# CONF is root-owned operator config (sourced, so root-writable only); the
# panel never writes it. Its path is fixed, shellcheck just cannot follow it.
# shellcheck source=/dev/null
# Sourced as root, so only if it is still root's alone: owned by root and
# writable by nobody else. Anything looser is ignored, not trusted.
conf_is_roots() {
    [ -f "$1" ] && [ ! -L "$1" ] || return 1
    case "$(stat -c '%u %A' -- "$1" 2>/dev/null)" in
        "0 -"????-??-?) ;;    # owner root; group and other not writable
        *) return 1 ;;
    esac
}
if conf_is_roots "$CONF"; then
    . "$CONF" 2>/dev/null || true
elif [ -e "$CONF" ]; then
    logger -t p4wnp1-sharehotspot "ignoring $CONF: not root-owned or writable by others" 2>/dev/null || true
fi

log() { logger -t p4wnp1-sharehotspot "$*" 2>/dev/null; echo "$*"; }

engine_ap_identity() {
    # Print the engine's stored AP SSID and PSK, one per line. Needs root: the
    # bearer token is root-only.
    #
    # The engine is believed only where nobody else can be: a socket owned by
    # root, in a directory owned by root that nobody else can write, under a
    # parent the same, and -- once connected, before the token is written --
    # a peer the kernel says is root. There is no fallback to a port. Exit 5
    # means the socket is there but is not the engine's.
    #
    # http.client follows no redirects and uses no proxy. A newline, CR or NUL
    # in either value is refused: both end up as lines in hostapd.conf.
    python3 -I - "$ENGINE_SOCKET" "$ENGINE_TOKEN" <<'PY'
import http.client, json, os, socket, stat, struct, sys
sock_path, token_path = sys.argv[1], sys.argv[2]

def roots_alone(st):
    return st.st_uid == 0 and not st.st_mode & 0o022

def engine_socket(path):
    """0 if path is the engine's socket, 3 if it is not there, 5 if not root's."""
    if not os.path.isabs(path):
        return 5
    directory = os.path.dirname(path)
    try:
        s = os.lstat(path)
    except OSError:
        return 3
    try:
        d, parent = os.lstat(directory), os.lstat(os.path.dirname(directory))
    except OSError:
        return 5
    if not (stat.S_ISDIR(parent.st_mode) and roots_alone(parent)):
        return 5
    if not (stat.S_ISDIR(d.st_mode) and roots_alone(d)):
        return 5
    if not (stat.S_ISSOCK(s.st_mode) and s.st_uid == 0):
        return 5
    return 0

class NotTheEngine(Exception):
    pass

class EngineConnection(http.client.HTTPConnection):
    def connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(self.timeout)
        try:
            s.connect(sock_path)
            cred = s.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i"))
            if struct.unpack("3i", cred)[1] != 0:
                raise NotTheEngine()
        except BaseException:
            s.close()
            raise
        self.sock = s

rc = engine_socket(sock_path)
if rc:
    sys.exit(rc)
try:
    with open(token_path) as f:
        token = f.read().strip()
except OSError:
    sys.exit(2)
try:
    conn = EngineConnection("localhost", timeout=5)
    conn.request("POST", "/api/v1/rpc/GetWiFiState", body=b"null", headers={
        "Content-Type": "application/json", "Authorization": "Bearer " + token})
    resp = conn.getresponse()
    if resp.status != 200:
        sys.exit(3)
    doc = json.loads(resp.read(1 << 20))
except NotTheEngine:
    sys.exit(5)
except Exception:
    sys.exit(3)
ap = ((doc.get("currentSettings") or {}).get("ap_BSS") or {}) if isinstance(doc, dict) else {}
ssid, psk = ap.get("SSID"), ap.get("PSK")
for v in (ssid, psk):
    if not isinstance(v, str) or not v or any(c in v for c in "\n\r\0"):
        sys.exit(4)
sys.stdout.write(ssid + "\n" + psk + "\n")
PY
}

load_identity() {
    # Fill SSID/PSK from the engine unless CONF already set both.
    [ -n "$SSID" ] && [ -n "$PSK" ] && return 0
    ident="$(engine_ap_identity)" || {
        if [ "$?" -eq 5 ]; then
            log "refusing to start: $ENGINE_SOCKET is not the engine's (not root's, or its directory is writable by others)"
        else
            log "refusing to start: could not read the engine's AP name and passphrase (is P4wnP1.service running?)"
        fi
        return 1
    }
    [ -n "$SSID" ] || SSID="$(printf '%s\n' "$ident" | sed -n 1p)"
    [ -n "$PSK" ]  || PSK="$(printf '%s\n' "$ident" | sed -n 2p)"
    return 0
}

sta_channel() {
    # The channel wlan0 is associated on RIGHT NOW. Empty if not connected.
    iw dev "$STA_IF" info 2>/dev/null | awk '/channel/{print $2; exit}'
}

sta_connected() {
    # Associated to a network (has an SSID) right now?
    [ -n "$(iw dev "$STA_IF" info 2>/dev/null | awk '/ssid/{print $2; exit}')" ]
}

ap_if_type() {
    iw dev "$AP_IF" info 2>/dev/null | awk '/type/{print $2; exit}'
}

arm_backstop() {
    # A delayed reboot that fires UNLESS disarmed -- the safety net for a radio
    # wedge that would otherwise take SSH down with no way back in.
    secs="$1"
    [ "$secs" -gt 0 ] 2>/dev/null || return 0
    command -v systemd-run >/dev/null 2>&1 || {
        log "backstop requested but systemd-run missing -- continuing without"
        return 0
    }
    systemctl stop "${BACKSTOP_UNIT}.timer" 2>/dev/null
    systemctl reset-failed "$BACKSTOP_UNIT" "${BACKSTOP_UNIT}.timer" 2>/dev/null || true
    if systemd-run --unit="$BACKSTOP_UNIT" --on-active="${secs}s" \
            --description="p4wnp1 sharehotspot bring-up backstop reboot" \
            /sbin/reboot >/dev/null 2>&1; then
        log "backstop reboot armed (+${secs}s)"
    else
        log "WARNING: could not arm backstop reboot -- continuing without"
    fi
}

disarm_backstop() {
    systemctl stop "${BACKSTOP_UNIT}.timer" 2>/dev/null \
        && log "backstop reboot disarmed"
    systemctl reset-failed "$BACKSTOP_UNIT" "${BACKSTOP_UNIT}.timer" 2>/dev/null || true
}

stop_services() {
    # Stop the hotspot daemons WITHOUT touching the vif (no churn).
    [ -f "$HOSTAPD_PID" ] && kill "$(cat "$HOSTAPD_PID" 2>/dev/null)" 2>/dev/null
    [ -f "$DNSMASQ_PID" ] && kill "$(cat "$DNSMASQ_PID" 2>/dev/null)" 2>/dev/null
    # -U 0: only root's. A user process can call itself anything, and must
    # not be able to make root kill it as ours (or look like ours, below).
    pkill -U 0 -f "hostapd .*${HOSTAPD_CONF}" 2>/dev/null
    pkill -f "dnsmasq .*${AP_IF}" 2>/dev/null
}

hotspot_running() {
    pgrep -U 0 -f "hostapd .*${HOSTAPD_CONF}" >/dev/null 2>&1 && ip link show "$AP_IF" >/dev/null 2>&1
}

sharing_wanted() {
    [ ! -e "$LOCAL_ONLY_FLAG" ]
}

ipt_add() {
    # Append a tagged rule unless it is already there. $1 is the table.
    t="$1"; shift
    iptables -t "$t" -C "$@" -m comment --comment "$RULE_TAG" 2>/dev/null \
        || iptables -t "$t" -A "$@" -m comment --comment "$RULE_TAG"
}

ipt_insert() {
    # Put a tagged rule at the TOP of a filter chain unless it is there.
    iptables -C "$@" -m comment --comment "$RULE_TAG" 2>/dev/null \
        || iptables -I "$@" -m comment --comment "$RULE_TAG"
}

ipt_del() {
    # Delete every copy of a tagged rule. Bounded, in case -D keeps "working".
    t="$1"; shift
    n=0
    while [ "$n" -lt 8 ] && iptables -t "$t" -D "$@" -m comment --comment "$RULE_TAG" 2>/dev/null; do
        n=$((n + 1))
    done
}

del_nat() {
    ipt_del nat    POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE
    ipt_del filter FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT
    ipt_del filter FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT
    # The untagged forms, as releases before 0.9.1 added them, so a hotspot
    # brought up by an older script is still torn down cleanly after an upgrade.
    iptables -t nat -D POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE 2>/dev/null
    iptables -D FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT 2>/dev/null
    iptables -D FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT 2>/dev/null
}

del_isolation() {
    ipt_del filter FORWARD -i "$AP_IF" -j DROP
    ipt_del filter FORWARD -o "$AP_IF" -j DROP
}

restore_forward() {
    # Put ip_forward back to what it was before enable_share() set it. Only a
    # literal 0 or 1 is ever written back.
    [ -f "$FWD_SAVE" ] || return 0
    prev="$(cat "$FWD_SAVE" 2>/dev/null)"
    case "$prev" in
        0|1) sysctl -w net.ipv4.ip_forward="$prev" >/dev/null 2>&1 ;;
    esac
    rm -f "$FWD_SAVE"
}

enable_share() {
    # NAT the hotspot's clients out through wlan0.
    del_isolation
    if [ ! -f "$FWD_SAVE" ]; then
        cat /proc/sys/net/ipv4/ip_forward > "$FWD_SAVE" 2>/dev/null || rm -f "$FWD_SAVE"
    fi
    sysctl -w net.ipv4.ip_forward=1 >/dev/null 2>&1
    ipt_add nat    POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE || return 1
    ipt_add filter FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT || return 1
    ipt_add filter FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT || return 1
}

disable_share() {
    # Local only: undo everything enable_share() did, then refuse to route
    # anything in or out of uap0 at all. Traffic TO this box (DHCP, the
    # console on :8000) is INPUT, not FORWARD, so it is untouched.
    del_nat
    restore_forward
    ipt_insert FORWARD -i "$AP_IF" -j DROP || return 1
    ipt_insert FORWARD -o "$AP_IF" -j DROP || return 1
}

cleanup() {
    # FULL teardown incl. the vif. Used by down(), and by up() ONLY on a failed
    # bring-up (where leaving a half-configured AP vif up is worse than the one
    # delete it costs).
    stop_services
    del_nat
    del_isolation
    restore_forward
    ip addr flush dev "$AP_IF" 2>/dev/null
    ip link set "$AP_IF" down 2>/dev/null
    iw dev "$AP_IF" del 2>/dev/null
    rm -f "$HOSTAPD_CONF" "$HOSTAPD_PID" "$DNSMASQ_PID" "$STATE_FILE"
}

ensure_ap_if() {
    # Reuse an existing __ap uap0 rather than delete/recreate it (see the
    # RADIO FRAGILITY note above). Only create the vif when it is absent, or
    # replace it when it exists but is somehow NOT an AP interface.
    cur="$(ap_if_type)"
    if [ "$cur" = "AP" ]; then
        return 0
    fi
    if [ -n "$cur" ] || ip link show "$AP_IF" >/dev/null 2>&1; then
        # Exists but wrong type -- the one unavoidable delete.
        ip link set "$AP_IF" down 2>/dev/null
        iw dev "$AP_IF" del 2>/dev/null
    fi
    phy="$(cat "/sys/class/net/${STA_IF}/phy80211/name" 2>/dev/null)"
    [ -n "$phy" ] || phy=phy0
    iw phy "$phy" interface add "$AP_IF" type __ap 2>/dev/null \
        || iw dev "$STA_IF" interface add "$AP_IF" type __ap 2>/dev/null \
        || { log "failed to create $AP_IF on $phy"; return 1; }
}

up() {
    mkdir -p "$RUN_DIR"
    backstop="${1:-$BACKSTOP_SECS}"

    load_identity || return 1
    if [ -z "$PSK" ] || [ "${#PSK}" -lt 8 ]; then
        log "refusing to start: passphrase shorter than 8 characters (set the engine's AP passphrase, or PSK in $CONF)"
        return 1
    fi

    ch="$(sta_channel)"
    if [ -z "$ch" ] || ! sta_connected; then
        # No STA uplink -> nothing to share, and no channel to lock onto.
        log "refusing to start: $STA_IF is not connected to a network to share"
        return 1
    fi

    # The BCM43439 allows ONE AP interface (iw: #{ AP } <= 1). If another hostapd
    # already holds it -- e.g. the engine's own AP on wlan0 -- ours is refused,
    # and the failed bring-up knocks the uplink off the network on the way out.
    # A zombie (stat Z) holds nothing, and its parent may never reap it.
    # Root's hostapd only: a user's process named hostapd holds no radio,
    # and must not be able to keep the hotspot from starting.
    if ps -C hostapd -o ruid=,stat=,args= 2>/dev/null \
            | awk '$1 == 0 && $2 !~ /^Z/' \
            | grep -vF -- "$HOSTAPD_CONF" | grep -q .; then
        log "refusing to start: another hostapd already holds the radio's only AP slot"
        return 1
    fi

    # If the hotspot is already up, this is a no-op re-assert: just refresh the
    # daemons on the existing vif. Never a down()+up() churn cycle.
    stop_services

    # Arm the safety net BEFORE the first radio operation, so even creating the
    # vif is covered.
    arm_backstop "$backstop"

    if ! ensure_ap_if; then
        cleanup
        disarm_backstop
        return 1
    fi
    # Keep NetworkManager's hands off the AP interface.
    nmcli dev set "$AP_IF" managed no 2>/dev/null || true
    ip addr flush dev "$AP_IF" 2>/dev/null
    ip addr add "$AP_CIDR" dev "$AP_IF" 2>/dev/null
    # And the address every P4wnP1 document, the web console and the
    # first-boot credentials file give for the console over Wi-Fi. It belongs
    # to the engine's OWN access point, which does not run on this device (it
    # would take wlan0 from NetworkManager), so a phone on this hotspot that
    # was told 172.24.0.1 reached nothing (seen 2026-12-06). As a /32 it adds
    # no route and no subnet: the phone sends it to its gateway, this box, which
    # answers because the address is local. Not handed out by DHCP and not the
    # gateway, so it cannot clash with the engine's AP; flushed with uap0.
    ip addr add "$P4WNP1_CONSOLE_ADDR/32" dev "$AP_IF" 2>/dev/null || true
    ip link set "$AP_IF" up

    # brcmfmac AP+STA stability mitigations. Concurrent AP+STA on the BCM43439
    # has wedged the whole device under sustained operation; the two known
    # firmware-level softeners are (1) turning Wi-Fi power-save OFF on both vifs
    # (the sleep/wake transitions are a common trigger) and (2) forcing the AP to
    # plain 802.11g with no HT/WMM aggregation (also set in hostapd.conf below).
    iw dev "$STA_IF" set power_save off 2>/dev/null || true
    iw dev "$AP_IF" set power_save off 2>/dev/null || true

    # The conf holds the passphrase, so it is 0600 from the moment it exists.
    # It used to be written under the unit's umask 022 and chmod'ed after:
    # world-readable for that window, in a directory anyone can list. rm first,
    # because umask only applies to a file being created, not to one truncated.
    rm -f "$HOSTAPD_CONF"
    ( umask 077; cat > "$HOSTAPD_CONF" ) <<EOF
interface=${AP_IF}
driver=nl80211
ssid=${SSID}
hw_mode=g
channel=${ch}
# brcmfmac AP+STA stability: plain 802.11g, no HT/WMM aggregation. Lower
# throughput, but the firmware is markedly less likely to wedge the radio.
ieee80211n=0
wmm_enabled=0
wpa=2
wpa_passphrase=${PSK}
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
auth_algs=1
ignore_broadcast_ssid=0
EOF
    chmod 600 "$HOSTAPD_CONF"

    # Share the wlan0 uplink, or isolate the hotspot. Done BEFORE hostapd so a
    # local-only hotspot never has a moment where it forwards. A failure here
    # tears the bring-up down: a hotspot that is meant to be local only and is
    # not is worse than no hotspot.
    if sharing_wanted; then
        enable_share || { log "could not set up internet sharing on $AP_IF"; cleanup; disarm_backstop; return 1; }
        mode="sharing $STA_IF"
    else
        disable_share || { log "could not isolate $AP_IF (local only)"; cleanup; disarm_backstop; return 1; }
        mode="local only, no internet"
    fi

    # Detach the daemon's stdio: -B double-forks, but if it inherits the caller's
    # pipe (e.g. an ssh session) that pipe never closes and the caller hangs.
    # A file is not a pipe, so this still never holds the caller open. 9>&-
    # likewise keeps the daemon from inheriting LOCK_FILE and holding it forever.
    if ! hostapd -B -P "$HOSTAPD_PID" "$HOSTAPD_CONF" >"$HOSTAPD_LOG" 2>&1 </dev/null 9>&-; then
        why="$(grep -m1 -iE 'fail|could not|unable|invalid' "$HOSTAPD_LOG" 2>/dev/null)"
        log "hostapd failed to start on $AP_IF (channel $ch)${why:+: $why}"
        cleanup
        disarm_backstop
        return 1
    fi

    # DHCP only (--port=0 disables the DNS listener) so we never fight the
    # system/engine dnsmasq instances already bound to :53. Clients get a
    # default route to us and resolve upstream through the NAT.
    dnsmasq --interface="$AP_IF" --bind-interfaces --except-interface=lo \
        --port=0 \
        --dhcp-range="${DHCP_LO},${DHCP_HI},255.255.255.0,12h" \
        --dhcp-option=3,"$AP_ADDR" --dhcp-option=6,"$DNS_SERVERS" \
        --dhcp-leasefile="$DNSMASQ_LEASES" \
        --pid-file="$DNSMASQ_PID" >/dev/null 2>&1 </dev/null 9>&- || {
            log "dnsmasq failed to start on $AP_IF"; cleanup; disarm_backstop; return 1; }

    # Confirm the STA uplink survived bringing the AP up. On this single-radio
    # chip a bad bring-up can drop wlan0; if that happened, tear the AP back down
    # (and leave the backstop ARMED -- if even teardown cannot revive the radio,
    # the reboot is the only way back).
    sleep 4
    if ! sta_connected; then
        log "uplink $STA_IF dropped after AP bring-up -- tearing AP down"
        cleanup
        if sta_connected; then
            disarm_backstop
        else
            log "uplink still down after teardown -- leaving backstop armed to recover"
        fi
        return 1
    fi

    # Healthy: uplink survived, AP is serving. Stand down the safety net.
    disarm_backstop
    printf 'ssid=%s\nchannel=%s\naddr=%s\n' "$SSID" "$ch" "$AP_ADDR" > "$STATE_FILE"
    log "hotspot up: SSID '$SSID' on channel $ch, $mode"
    return 0
}

down() {
    disarm_backstop
    cleanup
    log "hotspot down"
    return 0
}

set_sharing() {
    # `sharing on|off`: record the owner's choice and, if the hotspot is up,
    # apply it to the running hotspot in place -- rules only, the vif and the
    # daemons are left alone (see RADIO FRAGILITY). Root only, from the
    # p4wnp1_panel-sharehotspot-share / -localonly units.
    case "${1:-}" in
        on|off) ;;
        *) echo "usage: $0 sharing {on|off}" >&2; return 2 ;;
    esac
    mkdir -p "$(dirname "$LOCAL_ONLY_FLAG")" || return 1
    if [ "$1" = on ]; then
        rm -f "$LOCAL_ONLY_FLAG" || return 1
    else
        ( umask 022; : > "$LOCAL_ONLY_FLAG" ) || return 1
    fi
    if hotspot_running; then
        if [ "$1" = on ]; then
            enable_share || { log "could not turn internet sharing on"; return 1; }
            log "internet sharing on: hotspot clients reach the internet through $STA_IF"
        else
            disable_share || { log "could not turn internet sharing off"; return 1; }
            log "internet sharing off: hotspot is local only"
        fi
    else
        log "internet sharing $1: applies the next time the hotspot starts"
    fi
    return 0
}

take_lock() {
    # up, down and sharing all rewrite the same rules; one at a time. Daemons
    # started under the lock close fd 9 (9>&-) so they cannot keep holding it.
    mkdir -p "$RUN_DIR" || return 1
    command -v flock >/dev/null 2>&1 || return 0
    exec 9>"$LOCK_FILE" || return 1
    flock -w 60 9 || { log "another share-hotspot run is still going -- try again"; return 1; }
}

status() {
    active=no
    hotspot_running && active=yes
    echo "active=${active}"
    # The owner's setting. While active it is also what is applied: up() and
    # `sharing` both apply it, and nothing else touches these rules.
    echo "sharing=$( sharing_wanted && echo yes || echo no )"
    # The live SSID is recorded at bring-up; status never asks the engine.
    echo "ssid=$( [ -r "$STATE_FILE" ] && sed -n 's/^ssid=//p' "$STATE_FILE" )"
    echo "uplink_if=${STA_IF}"
    echo "uplink_connected=$( sta_connected && echo yes || echo no )"
    if [ -f "$STATE_FILE" ]; then
        echo "channel=$(sed -n 's/^channel=//p' "$STATE_FILE")"
    else
        echo "channel=$(sta_channel)"
    fi
    if [ "$active" = yes ] && [ -f "$DNSMASQ_LEASES" ]; then
        echo "clients=$(wc -l < "$DNSMASQ_LEASES" 2>/dev/null | tr -d ' ')"
    else
        echo "clients=0"
    fi
}

case "${1:-}" in
    up)      take_lock || exit 1; up "${2:-}" ;;
    down)    take_lock || exit 1; down ;;
    sharing) take_lock || exit 1; set_sharing "${2:-}" ;;
    status)  status ;;
    *) echo "usage: $0 {up [backstop_secs]|down|sharing on|off|status}" >&2; exit 2 ;;
esac
