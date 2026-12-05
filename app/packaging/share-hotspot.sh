#!/bin/sh
# p4wnp1-panel internet-sharing hotspot.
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
#
# Subcommands: up [backstop_secs] | down | status   (status prints key=value)
set -u

STA_IF=wlan0
AP_IF=uap0
AP_ADDR=192.168.44.1
AP_CIDR=192.168.44.1/24
AP_NET=192.168.44.0/24
DHCP_LO=192.168.44.50
DHCP_HI=192.168.44.150

RUN_DIR=/run/p4wnp1_panel
HOSTAPD_CONF="${RUN_DIR}/sharehotspot-hostapd.conf"
HOSTAPD_PID="${RUN_DIR}/sharehotspot-hostapd.pid"
HOSTAPD_LOG="${RUN_DIR}/sharehotspot-hostapd.log"
DNSMASQ_PID="${RUN_DIR}/sharehotspot-dnsmasq.pid"
DNSMASQ_LEASES="${RUN_DIR}/sharehotspot-dnsmasq.leases"
STATE_FILE="${RUN_DIR}/sharehotspot.state"

BACKSTOP_UNIT=p4wnp1-sharehotspot-backstop

# SSID/PSK come from a config the panel writes (sourced from the engine's live AP
# identity, so the onboarding QR joins THIS hotspot). Fall back to a built-in
# default only so `up` never fails silently with no network name.
CONF=/etc/p4wnp1_panel/sharehotspot.conf
SSID="P4wnP1"
PSK=""
# DNS servers handed to clients. We run DHCP-only (no local resolver -- the box
# already has system/engine dnsmasq instances on :53) and let clients resolve
# through the NAT, so these must be reachable upstream. Overridable in CONF.
DNS_SERVERS="1.1.1.1,8.8.8.8"
# Default backstop window (seconds) a bring-up self-recovers within if the radio
# wedges. 0 disables. `up <secs>` or BACKSTOP_SECS in the environment overrides.
BACKSTOP_SECS="${BACKSTOP_SECS:-0}"
[ -r "$CONF" ] && . "$CONF" 2>/dev/null || true

log() { logger -t p4wnp1-sharehotspot "$*" 2>/dev/null; echo "$*"; }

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
    pkill -f "hostapd .*${HOSTAPD_CONF}" 2>/dev/null
    pkill -f "dnsmasq .*${AP_IF}" 2>/dev/null
}

del_nat() {
    iptables -t nat -D POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE 2>/dev/null
    iptables -D FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT 2>/dev/null
    iptables -D FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT 2>/dev/null
}

cleanup() {
    # FULL teardown incl. the vif. Used by down(), and by up() ONLY on a failed
    # bring-up (where leaving a half-configured AP vif up is worse than the one
    # delete it costs).
    stop_services
    del_nat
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

    if [ -z "$PSK" ] || [ "${#PSK}" -lt 8 ]; then
        log "refusing to start: PSK missing or shorter than 8 chars (set $CONF)"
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
    if ps -C hostapd -o stat=,args= 2>/dev/null | grep -v '^Z' \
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
    ip link set "$AP_IF" up

    # brcmfmac AP+STA stability mitigations. Concurrent AP+STA on the BCM43439
    # has wedged the whole device under sustained operation; the two known
    # firmware-level softeners are (1) turning Wi-Fi power-save OFF on both vifs
    # (the sleep/wake transitions are a common trigger) and (2) forcing the AP to
    # plain 802.11g with no HT/WMM aggregation (also set in hostapd.conf below).
    iw dev "$STA_IF" set power_save off 2>/dev/null || true
    iw dev "$AP_IF" set power_save off 2>/dev/null || true

    cat > "$HOSTAPD_CONF" <<EOF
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

    # Detach the daemon's stdio: -B double-forks, but if it inherits the caller's
    # pipe (e.g. an ssh session) that pipe never closes and the caller hangs.
    # A file is not a pipe, so this still never holds the caller open.
    if ! hostapd -B -P "$HOSTAPD_PID" "$HOSTAPD_CONF" >"$HOSTAPD_LOG" 2>&1 </dev/null; then
        why="$(grep -m1 -iE 'fail|could not|unable|invalid' "$HOSTAPD_LOG" 2>/dev/null)"
        log "hostapd failed to start on $AP_IF (channel $ch)${why:+: $why}"
        cleanup
        disarm_backstop
        return 1
    fi

    # Share the wlan0 uplink.
    sysctl -w net.ipv4.ip_forward=1 >/dev/null 2>&1
    iptables -t nat -C POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE 2>/dev/null \
        || iptables -t nat -A POSTROUTING -s "$AP_NET" -o "$STA_IF" -j MASQUERADE
    iptables -C FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT 2>/dev/null \
        || iptables -A FORWARD -i "$AP_IF" -o "$STA_IF" -j ACCEPT
    iptables -C FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT 2>/dev/null \
        || iptables -A FORWARD -i "$STA_IF" -o "$AP_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT

    # DHCP only (--port=0 disables the DNS listener) so we never fight the
    # system/engine dnsmasq instances already bound to :53. Clients get a
    # default route to us and resolve upstream through the NAT.
    dnsmasq --interface="$AP_IF" --bind-interfaces --except-interface=lo \
        --port=0 \
        --dhcp-range="${DHCP_LO},${DHCP_HI},255.255.255.0,12h" \
        --dhcp-option=3,"$AP_ADDR" --dhcp-option=6,"$DNS_SERVERS" \
        --dhcp-leasefile="$DNSMASQ_LEASES" \
        --pid-file="$DNSMASQ_PID" >/dev/null 2>&1 </dev/null || {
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
    log "hotspot up: SSID '$SSID' on channel $ch, sharing $STA_IF"
    return 0
}

down() {
    disarm_backstop
    cleanup
    log "hotspot down"
    return 0
}

status() {
    active=no
    if pgrep -f "hostapd .*${HOSTAPD_CONF}" >/dev/null 2>&1 && ip link show "$AP_IF" >/dev/null 2>&1; then
        active=yes
    fi
    echo "active=${active}"
    echo "ssid=${SSID}"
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
    up)     up "${2:-}" ;;
    down)   down ;;
    status) status ;;
    *) echo "usage: $0 {up [backstop_secs]|down|status}" >&2; exit 2 ;;
esac
