#!/usr/bin/env bash
#
# test-share-hotspot.sh -- run the REAL share-hotspot script against a real
#                          netfilter stack and assert what it did to it.
#
#   ./engine/test-share-hotspot.sh
#
# What it covers: the "Share internet" setting. With sharing on, the hotspot's
# clients are NATed out through wlan0; with it off (local only) nothing is
# forwarded, ip_forward is put back to what it was, and an explicit DROP keeps
# uap0 off every other interface. Turning sharing on or off while the hotspot
# is up must apply in place, without touching the radio, and `down` must leave
# iptables and ip_forward EXACTLY as they were before `up`.
#
# What it cannot cover: the radio. There is no brcmfmac here, so iw, hostapd
# and dnsmasq are stand-ins (a dummy uap0, and processes whose command lines
# look like the daemons'). Everything the script does to iptables, sysctl, the
# flag file and the lock is the real thing, in a throwaway privileged
# container (privileged only so sysctl can write net.ipv4.ip_forward).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPT="$HERE/panel-support/share-hotspot.sh"
[ -f "$SCRIPT" ] || { echo "missing $SCRIPT" >&2; exit 2; }

docker run --pull=never --rm -i --privileged --platform linux/arm64 \
    -v "$SCRIPT:/src/share-hotspot:ro" debian:trixie-slim bash -s <<'SCRIPT'
set -uo pipefail
PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); printf '  \033[1;32mPASS\033[0m  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  \033[1;31mFAIL\033[0m  %s\n' "$1"; }
check(){ if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
no()   { if eval "$2" >/dev/null 2>&1; then bad "$1"; else ok "$1"; fi; }

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null 2>&1
apt-get install -y -qq --no-install-recommends iptables iproute2 procps kmod >/dev/null 2>&1 \
    || { echo "could not install iptables/iproute2/procps" >&2; exit 2; }

install -m 0755 /src/share-hotspot /usr/lib/share-hotspot
H=/usr/lib/share-hotspot
FLAG=/var/lib/p4wnp1/sharehotspot.local-only
mkdir -p /var/lib/p4wnp1 /etc/p4wnp1 /usr/local/sbin
# CONF supplies the AP identity, so the engine (and python) are not needed.
printf "SSID='TestNet'\nPSK='longenoughpsk'\n" > /etc/p4wnp1/sharehotspot.conf

# --- stand-ins for the radio ----------------------------------------------
ip link add wlan0 type dummy && ip link set wlan0 up
cat > /usr/local/sbin/iw <<'EOF'
#!/bin/sh
# Just enough of iw: wlan0 is associated on channel 6; uap0 is an AP once it
# exists; interface add/del make and remove a dummy uap0.
case "$*" in
  "dev wlan0 info") printf 'Interface wlan0\n\tssid HomeNet\n\ttype managed\n\tchannel 6 (2437 MHz)\n' ;;
  "dev uap0 info")  ip link show uap0 >/dev/null 2>&1 && printf 'Interface uap0\n\ttype AP\n' || exit 1 ;;
  *"interface add uap0"*) ip link add uap0 type dummy ;;
  "dev uap0 del")   ip link del uap0 ;;
  *power_save*)     exit 0 ;;
  *) exit 1 ;;
esac
EOF
cat > /usr/local/sbin/hostapd <<'EOF'
#!/bin/bash
# hostapd -B -P <pidfile> <conf>: leave a process whose command line matches
# what share-hotspot looks for, and write its pid.
pidf="$3"; conf="$4"
( exec -a "hostapd -B $conf" sleep 100000 ) </dev/null >/dev/null 2>&1 &
echo $! > "$pidf"
EOF
cat > /usr/local/sbin/dnsmasq <<'EOF'
#!/bin/bash
pidf=""; for a in "$@"; do case "$a" in --pid-file=*) pidf="${a#--pid-file=}" ;; esac; done
( exec -a "dnsmasq --interface=uap0" sleep 100000 ) </dev/null >/dev/null 2>&1 &
echo $! > "$pidf"
EOF
chmod 0755 /usr/local/sbin/iw /usr/local/sbin/hostapd /usr/local/sbin/dnsmasq
# The hostapd conf holds the passphrase. This chmod stand-in (share-hotspot puts
# /usr/local/sbin first on PATH) records the mode the conf had BEFORE the
# script's own chmod 600 -- the mode it was born with. It used to be born 0644.
cat > /usr/local/sbin/chmod <<'EOF'
#!/bin/sh
for a in "$@"; do last="$a"; done
case "$last" in *sharehotspot-hostapd.conf) stat -c %a "$last" >> /tmp/conf-born-mode ;; esac
exec /bin/chmod "$@"
EOF
/bin/chmod 0755 /usr/local/sbin/chmod
# A world-readable conf left by an older script: must not be reused as is.
mkdir -p /run/p4wnp1_panel
echo stale > /run/p4wnp1_panel/sharehotspot-hostapd.conf
/bin/chmod 0644 /run/p4wnp1_panel/sharehotspot-hostapd.conf

# A rule somebody else owns, which no teardown of ours may remove.
iptables -A FORWARD -i wlan0 -o lo -j ACCEPT
# Every rule and policy in the two tables we touch, plus ip_forward. -S, not
# iptables-save: save prints a table only once something has loaded it, so the
# nat table "appearing" would read as a change.
snapshot() { iptables -S; iptables -t nat -S; echo "fwd=$(cat /proc/sys/net/ipv4/ip_forward)"; }
tagged()   { iptables-save | grep -c -- '--comment p4wnp1-sharehotspot' || true; }
fwd()      { cat /proc/sys/net/ipv4/ip_forward; }
st()       { "$H" status | sed -n "s/^$1=//p"; }

if ! iptables -A INPUT -m comment --comment probe -j ACCEPT 2>/dev/null; then
    echo "this kernel has no xt_comment; cannot run" >&2; exit 2
fi
iptables -D INPUT -m comment --comment probe -j ACCEPT

echo "--- sharing on (the default), ip_forward was 0"
sysctl -qw net.ipv4.ip_forward=0
BEFORE="$(snapshot)"
check "up succeeds"                          'timeout 60 "$H" up'
check "hostapd conf born 0600, never readable" '[ -s /tmp/conf-born-mode ] && [ "$(sort -u /tmp/conf-born-mode)" = 600 ]'
check "hostapd conf is 0600 now"             '[ "$(stat -c %a /run/p4wnp1_panel/sharehotspot-hostapd.conf)" = 600 ]'
check "status: active=yes"                   '[ "$(st active)" = yes ]'
check "status: sharing=yes"                  '[ "$(st sharing)" = yes ]'
check "ip_forward turned on"                 '[ "$(fwd)" = 1 ]'
check "MASQUERADE out wlan0, tagged"         'iptables-save -t nat | grep -- "-s 192.168.44.0/24 -o wlan0 .*p4wnp1-sharehotspot.* -j MASQUERADE"'
check "FORWARD uap0->wlan0 accepted"         'iptables-save -t filter | grep -- "-i uap0 -o wlan0 .*p4wnp1-sharehotspot.* -j ACCEPT"'
no    "no local-only DROP while sharing"     'iptables-save -t filter | grep -- "-j DROP"'
check "console addresses on uap0"            'ip -4 addr show uap0 | grep 192.168.44.1/24 && ip -4 addr show uap0 | grep 172.24.0.1/32'
PID1="$(cat /run/p4wnp1_panel/sharehotspot-hostapd.pid)"

echo "--- sharing off while up: applied in place"
check "sharing off succeeds (no lock leak)"  'timeout 20 "$H" sharing off'
check "flag written"                         '[ -f "$FLAG" ]'
check "status: sharing=no"                   '[ "$(st sharing)" = no ]'
check "status: still active"                 '[ "$(st active)" = yes ]'
check "hostapd not restarted (no radio churn)" '[ "$(cat /run/p4wnp1_panel/sharehotspot-hostapd.pid)" = "$PID1" ] && kill -0 "$PID1"'
check "ip_forward back to 0"                 '[ "$(fwd)" = 0 ]'
no    "no MASQUERADE"                        'iptables-save -t nat | grep -- MASQUERADE'
no    "no FORWARD accept for uap0"           'iptables-save -t filter | grep -- "-i uap0 -o wlan0"'
check "DROP in from uap0"                    'iptables-save -t filter | grep -- "-A FORWARD -i uap0 .*-j DROP"'
check "DROP out to uap0"                     'iptables-save -t filter | grep -- "-A FORWARD -o uap0 .*-j DROP"'
check "DROPs are first in FORWARD"           '[ "$(iptables -S FORWARD | sed -n 2p | grep -c DROP)" = 1 ]'
check "console addresses kept"               'ip -4 addr show uap0 | grep 192.168.44.1/24 && ip -4 addr show uap0 | grep 172.24.0.1/32'
check "sharing off twice: no duplicate rules" 'timeout 20 "$H" sharing off && [ "$(tagged)" = 2 ]'

echo "--- sharing on again while up"
check "sharing on succeeds"                  'timeout 20 "$H" sharing on'
check "flag removed"                         '[ ! -e "$FLAG" ]'
check "status: sharing=yes"                  '[ "$(st sharing)" = yes ]'
check "ip_forward on"                        '[ "$(fwd)" = 1 ]'
check "MASQUERADE back"                      'iptables-save -t nat | grep -- MASQUERADE'
no    "DROPs gone"                           'iptables-save -t filter | grep -- "-j DROP"'
check "exactly three tagged rules"           '[ "$(tagged)" = 3 ]'

echo "--- down restores everything"
check "down succeeds"                        'timeout 20 "$H" down'
check "iptables and ip_forward as before up" '[ "$(snapshot)" = "$BEFORE" ]'
check "a rule we do not own survived"       'iptables -C FORWARD -i wlan0 -o lo -j ACCEPT'
no    "uap0 gone"                            'ip link show uap0'

echo "--- local only from the start, ip_forward was 1 (set by another owner)"
sysctl -qw net.ipv4.ip_forward=1
check "sharing off while down succeeds"      'timeout 20 "$H" sharing off'
check "nothing applied while down"           '[ "$(tagged)" = 0 ]'
BEFORE="$(snapshot)"
check "up succeeds"                          'timeout 60 "$H" up'
check "status: sharing=no"                   '[ "$(st sharing)" = no ]'
check "ip_forward left at 1, not touched"    '[ "$(fwd)" = 1 ]'
no    "no MASQUERADE"                        'iptables-save -t nat | grep -- MASQUERADE'
check "uap0 isolated by DROP"                'iptables-save -t filter | grep -- "-A FORWARD -i uap0 .*-j DROP"'
check "down succeeds"                        'timeout 20 "$H" down'
check "iptables and ip_forward as before up" '[ "$(snapshot)" = "$BEFORE" ]'

echo "--- an upgrade: rules an older script added without a tag"
sysctl -qw net.ipv4.ip_forward=0
BEFORE="$(snapshot)"
check "up succeeds"                          'timeout 60 "$H" up'
iptables -t nat -A POSTROUTING -s 192.168.44.0/24 -o wlan0 -j MASQUERADE
iptables -A FORWARD -i uap0 -o wlan0 -j ACCEPT
check "sharing on removes old untagged forms too" 'timeout 20 "$H" sharing on && timeout 20 "$H" down && [ "$(snapshot)" = "$BEFORE" ]'
rm -f "$FLAG"

echo "--- the setting itself"
check "status runs unprivileged"             'setpriv --reuid=65534 --regid=65534 --clear-groups "$H" status | grep "^sharing=yes$"'
touch "$FLAG"
check "unprivileged status sees local only"  'setpriv --reuid=65534 --regid=65534 --clear-groups "$H" status | grep "^sharing=no$"'
no    "unprivileged user cannot change it"   'setpriv --reuid=65534 --regid=65534 --clear-groups "$H" sharing on && [ ! -e "$FLAG" ]'
check "flag still there"                     '[ -e "$FLAG" ]'
no    "a bad argument is refused"            '"$H" sharing maybe'
check "and changes nothing"                  '[ -e "$FLAG" ]'
check "flag is world-readable, root-owned"   '[ "$(stat -c %U "$FLAG")" = root ] && [ -r "$FLAG" ]'

echo
printf -- '---- %d passed, %d failed ----\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
SCRIPT
