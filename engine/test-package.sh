#!/usr/bin/env bash
#
# test-package.sh -- install, upgrade, remove and purge the engine package with
#                    a real dpkg, and assert what it did to the machine.
#
#   ./engine/test-package.sh
#
# WHY A CONTAINER AND NOT A DRY RUN
#
# The claims this package makes are all about SIDE EFFECTS -- a symlink exists,
# credentials are 0600, the operator's tree survives a remove, NetworkManager
# was left alone. A dry run proves none of those. So this runs real dpkg
# against a real Debian trixie arm64 filesystem and then looks at it.
#
# It is not the device. It cannot be: there is no CM0 here, dwc2 has nothing to
# bind to and systemd is not running as pid 1 inside the container. What it DOES
# cover is every line of the maintainer scripts that touches the filesystem,
# which is where a packaging bug eats somebody's work.
#
# THE TEST THAT MATTERS MOST
#
# "NetworkManager was not disabled" is the whole reason this package exists
# instead of install.sh. It is asserted here by installing NetworkManager
# first, taking the enablement state before and after, and comparing -- not by
# grepping the postinst for the absence of a command, which would pass just as
# happily if the postinst were empty.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEB="$(ls -t "$HERE"/dist/p4wnp1-aloa_*_arm64.deb 2>/dev/null | head -1)"
[ -n "$DEB" ] || { echo "no .deb in engine/dist -- run build-engine-deb.sh first" >&2; exit 2; }

echo "testing $(basename "$DEB")"

docker run --pull=never -i --platform linux/arm64 \
    -v "$HERE/dist:/deb:ro" debian:trixie-slim bash -s <<'SCRIPT'
set -uo pipefail
PASS=0; FAIL=0; SKIP=0
ok()   { PASS=$((PASS+1)); printf '  \033[1;32mPASS\033[0m  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  \033[1;31mFAIL\033[0m  %s\n' "$1"; }
# A skipped check is printed, counted and named. An invisible skip is how a
# suite reports 27 passes while the one assertion that mattered never ran.
skip() { SKIP=$((SKIP+1)); printf '  \033[1;33mSKIP\033[0m  %s (%s)\n' "$1" "$2"; }
check(){ if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
no()   { if eval "$2" >/dev/null 2>&1; then bad "$1"; else ok "$1"; fi; }

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null 2>&1

DEB=$(ls -t /deb/p4wnp1-aloa_*_arm64.deb | head -1)

# --- the NetworkManager control -------------------------------------------
#
# Install it so there is something to leave alone, then record its enablement
# BEFORE our package goes anywhere near the machine.
#
# The ordering here is load-bearing and the first version of this test got it
# wrong: it read the "before" state before network-manager (and therefore
# systemctl) existed, captured the string "systemctl: command not found", and
# then compared that against "enabled" afterwards -- reporting that the
# installer had seized networking when it had not touched it. The check was
# measuring the container, not the package. Written the other way round it
# would have PASSED just as wrongly.
# systemd is named explicitly. Installing network-manager with
# --no-install-recommends does NOT pull it in, so the first version of this
# test had no systemctl, skipped the check, and reported a clean run with the
# one assertion that matters never executed.
NM_STATE=unavailable
apt-get install -y -qq --no-install-recommends systemd network-manager dosfstools >/dev/null 2>&1 || true
if command -v systemctl >/dev/null 2>&1 && [ -f /usr/lib/systemd/system/NetworkManager.service ]; then
    systemctl enable NetworkManager >/dev/null 2>&1 || true
    NM_BEFORE=$(systemctl is-enabled NetworkManager 2>/dev/null || echo unknown)
    # Only meaningful if we actually got it into a known state to begin with.
    case "$NM_BEFORE" in
        enabled|disabled) NM_STATE=ready ;;
        *)                NM_STATE=indeterminate ;;
    esac
    echo "  (NetworkManager before install: $NM_BEFORE)"
fi

echo
echo "== install =="
apt-get install -y -qq "$DEB" >/tmp/install.log 2>&1 || { echo "INSTALL FAILED"; tail -30 /tmp/install.log; exit 1; }

check "binaries installed"                 '[ -x /usr/local/bin/P4wnP1_service ] && [ -x /usr/local/bin/P4wnP1_cli ]'
# An in-place update on a package install shadows apt's units from
# /etc/systemd/system forever. So the updater is shipped only if it refuses.
if [ -x /usr/local/bin/p4wnp1-update ]; then
    UPD_OUT=$(/usr/local/bin/p4wnp1-update --file /nonexistent 2>&1); UPD_RC=$?
    check "the shipped updater refuses a package install" '[ "$UPD_RC" -ne 0 ] && echo "$UPD_OUT" | grep -q "apt"'
else
    ok "no updater shipped that would overwrite apt's files"
fi
no    "nothing installed into /etc/systemd/system" '[ -e /etc/systemd/system/P4wnP1.service ]'
check "pristine payload present"           '[ -d /usr/share/p4wnp1-aloa/payload/keymaps ]'
check "live tree seeded"                   '[ -d /var/lib/p4wnp1/keymaps ] && [ -d /var/lib/p4wnp1/HIDScripts ]'
check "/usr/local/P4wnP1 is a symlink"     '[ -L /usr/local/P4wnP1 ]'
check "symlink points at /var/lib/p4wnp1"  '[ "$(readlink /usr/local/P4wnP1)" = /var/lib/p4wnp1 ]'
check "hardcoded PATH_ROOT resolves"       '[ -d /usr/local/P4wnP1/keymaps ]'
check "ums/ exists for the operator"       '[ -d /var/lib/p4wnp1/ums ]'
# Both folders the engine lists from: without them mass storage had nothing
# to offer and no UI could make anything (found on the device, 2026-12-06).
check "both image folders exist"           '[ -d /var/lib/p4wnp1/ums/flashdrive ] && [ -d /var/lib/p4wnp1/ums/cdrom ]'
check "a starter drive image was made"     '[ -s /var/lib/p4wnp1/ums/flashdrive/P4wnP1-drive.bin ]'
check "...and it is a FAT filesystem"      'head -c 512 /var/lib/p4wnp1/ums/flashdrive/P4wnP1-drive.bin | od -An -c | grep -q "F   A   T"'
check "...under the name the engine allows" 'ls /var/lib/p4wnp1/ums/flashdrive | grep -qx "P4wnP1-drive.bin"'
check "unit installed"                     '[ -f /usr/lib/systemd/system/P4wnP1.service ]'
# The engine never read the SSID and key postinst used to generate here, and
# first boot put that SSID in the join QR: a network that did not exist.
no    "no unused Wi-Fi name/key generated"  '[ -e /etc/p4wnp1/initial.conf ]'
no    "postinst sends nobody to initial.conf" 'grep -q "initial.conf (0600)" /tmp/install.log'
check "postinst names the real Wi-Fi key"  'grep -q "generated-ap.psk" /tmp/install.log'
# share-hotspot's pgrep/pkill/ps/sysctl; procps is not Essential.
check "procps is a dependency"             'dpkg-query -W -f="\${Depends}" p4wnp1-aloa | grep -qw procps'
# Auto-start is global; only the panel's users (sudo) may get a panel.
check "auto-start gated on the sudo group" 'grep -qx "ConditionGroup=sudo" /usr/lib/systemd/user/p4wnp1_panel-gate.service'
check "VERSION recorded"                   '[ -s /var/lib/p4wnp1/VERSION ]'
# The panel reads this marker as "expect the engine on its socket, never on
# port 8000". It is only worth anything if nobody but root can take it away.
M=/usr/lib/p4wnp1-aloa/api-socket
check "socket marker shipped, root's, 0644"  '[ "$(stat -c "%U %a %F" $M)" = "root 644 regular file" ]'
check "...in a directory only root can write" '[ "$(stat -c "%U %a" /usr/lib/p4wnp1-aloa)" = "root 755" ]'
check "...naming the socket the engine makes" '[ "$(cat $M)" = /run/p4wnp1-engine/api.sock ] && grep -q -a -F "$(cat $M)" /usr/local/bin/P4wnP1_service'
no    "the hotspot helper never asks port 8000" 'grep -q "127.0.0.1:8000" /usr/lib/p4wnp1-aloa/share-hotspot'
# The engine starts dnsmasq itself, per interface. The `dnsmasq` package would
# also enable a system DNS server on 0.0.0.0:53 -- on the owner's home LAN.
check "dnsmasq binary present for the engine" '[ -x /usr/sbin/dnsmasq ]'
no    "no system dnsmasq.service pulled in"   '[ -e /usr/lib/systemd/system/dnsmasq.service ] || [ -e /lib/systemd/system/dnsmasq.service ]'

# NetworkManager keeps running for wlan0 (the home Wi-Fi, the remote-control
# path) and stays off every interface P4wnP1 runs itself. The panel used to
# STOP NetworkManager whenever a USB network function was deployed, which
# took wlan0 down with it. One file: a second one setting unmanaged-devices
# would replace this list, not add to it.
NMC=/usr/lib/NetworkManager/conf.d/90-p4wnp1-unmanaged.conf
NML="$(grep -h "^unmanaged-devices=" /usr/lib/NetworkManager/conf.d/*.conf 2>/dev/null)"
check "NM drop-in installed"                   '[ -f $NMC ]'
for i in uap0 usb0 usb1 usbeth bteth; do
check "NM leaves $i to P4wnP1"                 "printf '%s' \"\$NML\" | tr ';=' '\\n\\n' | grep -qx interface-name:$i"
done
no    "NM still manages wlan0"                 "printf '%s' \"\$NML\" | grep -q wlan0"
check "only one file sets unmanaged-devices"   '[ "$(grep -l "^unmanaged-devices=" /usr/lib/NetworkManager/conf.d/*.conf | wc -l)" -eq 1 ]'
no    "the old uap0-only drop-in is gone"      '[ -e /usr/lib/NetworkManager/conf.d/90-p4wnp1-uap0.conf ]'

# "Share internet": two oneshot units with the choice baked in, startable by
# the sudo group and nothing more. The panel must never get a way to hand root
# an argument, so the ExecStart lines are fixed and the grant is `start` only.
# (The netfilter behaviour itself is engine/test-share-hotspot.sh.)
U=/usr/lib/systemd/system
R=/usr/share/polkit-1/rules.d/60-p4wnp1-panel.rules
check "share unit runs 'sharing on', fixed"    'grep -qx "ExecStart=/usr/lib/p4wnp1-aloa/share-hotspot sharing on" $U/p4wnp1_panel-sharehotspot-share.service'
check "local-only unit runs 'sharing off'"     'grep -qx "ExecStart=/usr/lib/p4wnp1-aloa/share-hotspot sharing off" $U/p4wnp1_panel-sharehotspot-localonly.service'
no    "setting units never stay active"        'grep -q "^RemainAfterExit" $U/p4wnp1_panel-sharehotspot-share.service $U/p4wnp1_panel-sharehotspot-localonly.service'
check "polkit names both setting units"        'grep -q "p4wnp1_panel-sharehotspot-share.service" $R && grep -q "p4wnp1_panel-sharehotspot-localonly.service" $R'
check "status reports the setting"             '/usr/lib/p4wnp1-aloa/share-hotspot status | grep -x "sharing=yes"'

echo
echo "== auto-start: decided before the launcher draws, never strands the screen =="
# Boot used to show the launcher for 8.5 s before the panel replaced it: the
# gate fired from a timer 8 s after login (and, before AccuracySec=1s, up to
# 68 s). Now the timer's Wants= starts the gate with the session, ordered
# before APPLaunch, so the launcher waits while the gate decides. There is no
# systemd as pid 1 here, so the boot itself is checked on the device; this
# checks the units say it, that systemd parses them, and every decision.
T=/usr/lib/systemd/user/p4wnp1_panel-gate.timer
GS=/usr/lib/systemd/user/p4wnp1_panel-gate.service
G=/usr/lib/p4wnp1-aloa/panel-gate
check "the timer starts the gate with the session" 'grep -qx "Wants=p4wnp1_panel-gate.service" $T'
check "...and its own trigger is immediate"       'grep -qx "OnStartupSec=0" $T && grep -qx "AccuracySec=1s" $T'
check "the launcher waits for the gate"           'grep -qx "Before=APPLaunch.service" $GS'
no    "...ordering only, never a dependency"      'grep -qE "^(Requires|Requisite|BindsTo|Wants|PartOf)=.*APPLaunch" $GS'
check "the gate runs once a session"              'grep -qx "RemainAfterExit=yes" $GS'
check "...and cannot hold the launcher past 30 s" 'grep -qx "TimeoutStartSec=30s" $GS'
check "the gate unit runs the packaged gate"      'grep -qx "ExecStart=$G" $GS'
check "the gate is executable"                    '[ -x $G ]'
check "...and parses as POSIX sh (dash)"          'dash -n $G'
if command -v systemd-analyze >/dev/null 2>&1; then
    # A misspelt key first. verify only warns about one ("Unknown key ...,
    # ignoring") and still exits 0, and a unit it cannot find is silent on the
    # words below; if it cannot flag this copy here, its silence proves nothing.
    mkdir -p /tmp/verify-bad
    sed 's/^AccuracySec=/AccuracySecs=/' "$T" >/tmp/verify-bad/p4wnp1_panel-gate.timer
    cp "$GS" /tmp/verify-bad/
    systemd-analyze verify /tmp/verify-bad/p4wnp1_panel-gate.timer >/tmp/verify-bad.log 2>&1
    check "systemd-analyze flags a misspelt key here" 'grep -q "Unknown key .AccuracySecs." /tmp/verify-bad.log'
    systemd-analyze verify "$T" "$GS" >/tmp/verify.log 2>&1; echo $? >/tmp/verify.rc
    check "systemd parses both gate units cleanly"   '[ "$(cat /tmp/verify.rc)" -eq 0 ] && ! grep -qiE "unknown|invalid|failed|ignoring|not found" /tmp/verify.log'
    rm -rf /tmp/verify-bad
else
    skip "systemd parses both gate units cleanly" "no systemd-analyze"
fi

# The gate's decisions, with the commands it calls replaced: curl answers on
# the Nth request (never, without up-at), sleep returns at once, pgrep finds a
# panel when panel-open exists, and systemctl records every call, reports the
# engine's unit as engine-state/engine-enabled say, fails to start the panel
# when panel-fails exists, reports the boot splash (fb_load) as splash says and
# fails to stop it when splash-stop-fails exists. The framebuffer and the
# backlight are files (P4WNP1_GATE_FB, P4WNP1_GATE_BACKLIGHT); sleep "draws"
# into that framebuffer on its Nth call when draw-at says N. The panel's files
# are stand-ins when the panel is not installed here.
FB=/tmp/gate-bin; S=/tmp/gate-state; mkdir -p "$FB" "$S"
cat >"$FB/curl" <<'FAKE'
#!/bin/sh
n=$(( $(cat /tmp/gate-state/curls 2>/dev/null || echo 0) + 1 )); echo "$n" >/tmp/gate-state/curls
echo "$*" >>/tmp/gate-state/curl-args
[ -f /tmp/gate-state/up-at ] && [ "$n" -ge "$(cat /tmp/gate-state/up-at)" ]
FAKE
cat >"$FB/sleep" <<'FAKE'
#!/bin/sh
echo "$*" >>/tmp/gate-state/sleeps
if [ -f /tmp/gate-state/draw-at ] && [ "$(wc -l </tmp/gate-state/sleeps)" -ge "$(cat /tmp/gate-state/draw-at)" ]; then
    printf '\377' | dd of=/tmp/gate-fb bs=1 seek=50000 conv=notrunc 2>/dev/null
fi
FAKE
cat >"$FB/pgrep" <<'FAKE'
#!/bin/sh
echo "$*" >/tmp/gate-state/pgrep-args
[ -f /tmp/gate-state/panel-open ]
FAKE
cat >"$FB/systemctl" <<'FAKE'
#!/bin/sh
echo "$*" >>/tmp/gate-state/calls
case "$*" in
    "is-active P4wnP1.service")  s=$(cat /tmp/gate-state/engine-state); echo "$s"; [ "$s" = active ] ;;
    "is-enabled P4wnP1.service") s=$(cat /tmp/gate-state/engine-enabled); echo "$s"; [ "$s" = enabled ] ;;
    "--user start p4wnp1_panel.service")
        cat /tmp/gate-bl/brightness >/tmp/gate-state/bl-at-panel 2>/dev/null
        [ ! -f /tmp/gate-state/panel-fails ] ;;
    "show -p SubState --value fb_load.service") cat /tmp/gate-state/splash ;;
    "--no-ask-password stop fb_load.service") [ ! -f /tmp/gate-state/splash-stop-fails ] ;;
esac
FAKE
chmod +x "$FB"/*
STANDIN=""
for f in /usr/lib/p4wnp1_panel/launch /usr/bin/p4wnp1_panel; do
    if [ ! -e "$f" ]; then
        mkdir -p "$(dirname "$f")" && printf '#!/bin/sh\n' >"$f" && chmod 0755 "$f"
        STANDIN="$STANDIN $f"
    fi
done
gate() {  # gate <engine answers on request N, or ""> <panel open: yes|no> [engine is-active] [engine is-enabled] [panel start fails: yes]
    # Set in front of the call: SPLASH_STATE (fb_load's SubState, default
    # dead), SPLASH_STOP=fails, FRAME=blank|drawn|missing (default blank),
    # DRAW_AT=N, SAVED_BL=N (the owner's saved brightness), NO_BL=yes.
    rm -f "$S"/*
    if [ -n "$1" ]; then echo "$1" >"$S/up-at"; fi
    if [ "$2" = yes ]; then touch "$S/panel-open"; fi
    echo "${3:-active}" >"$S/engine-state"
    echo "${4:-enabled}" >"$S/engine-enabled"
    if [ "${5:-}" = yes ]; then touch "$S/panel-fails"; fi
    echo "${SPLASH_STATE:-dead}" >"$S/splash"
    if [ "${SPLASH_STOP:-}" = fails ]; then touch "$S/splash-stop-fails"; fi
    if [ -n "${DRAW_AT:-}" ]; then echo "$DRAW_AT" >"$S/draw-at"; fi
    rm -f /tmp/gate-fb
    case "${FRAME:-blank}" in
        blank) head -c 108800 /dev/zero >/tmp/gate-fb ;;
        drawn) head -c 108800 /dev/zero >/tmp/gate-fb
               printf '\377' | dd of=/tmp/gate-fb bs=1 seek=50000 conv=notrunc 2>/dev/null ;;
    esac
    rm -rf /tmp/gate-bl /tmp/gate-home; mkdir -p /tmp/gate-home
    if [ "${NO_BL:-}" != yes ]; then
        mkdir -p /tmp/gate-bl; echo 100 >/tmp/gate-bl/max_brightness; echo 75 >/tmp/gate-bl/brightness
    fi
    if [ -n "${SAVED_BL:-}" ]; then
        mkdir -p /tmp/gate-home/.config/cardputerzero
        printf '{\n    "volume": 30,\n    "screensaver_brightness": 5,\n    "brightness": %s\n}\n' "$SAVED_BL" \
            >/tmp/gate-home/.config/cardputerzero/config.json
    fi
    # ENGINE_SOCKET=yes: the engine's socket exists (a real socket file; the
    # stand-in curl still decides whether it "answers"). Otherwise the gate is
    # pointed at a path with nothing there, whatever this container has.
    rm -f /tmp/gate.sock
    if [ "${ENGINE_SOCKET:-}" = yes ]; then
        perl -MIO::Socket::UNIX -e 'IO::Socket::UNIX->new(Local => "/tmp/gate.sock", Listen => 1) or die' \
            || python3 -c 'import socket; socket.socket(socket.AF_UNIX).bind("/tmp/gate.sock")'
    fi
    HOME=/tmp/gate-home P4WNP1_GATE_FB=/tmp/gate-fb P4WNP1_GATE_BACKLIGHT=/tmp/gate-bl \
        P4WNP1_GATE_SOCKET=/tmp/gate.sock \
        PATH="$FB:$PATH" "$G" >"$S/out" 2>&1
    echo $? >"$S/rc"
}
line() { grep -nx -- "$1" "$S/calls" | head -1 | cut -d: -f1; }
gate 1 no
check "engine up: the gate opens the panel"       'grep -qx -- "--user start p4wnp1_panel.service" $S/calls'
check "...cancelling the launcher's start first"  '[ "$(line "--user stop APPLaunch.service")" -lt "$(line "--user start p4wnp1_panel.service")" ]'
no    "...without waiting"                        '[ -e $S/sleeps ]'
no    "...or asking systemd about the engine"     'grep -q "P4wnP1.service" $S/calls'
check "...after asking about this user's panel by exact name" 'grep -qx -- "-x -u $(id -u) p4wnp1_panel" $S/pgrep-args'
no    "...and, with no socket there, asks port 8000 as an older engine needs" 'grep -q -- "--unix-socket" $S/curl-args || ! grep -q "http://127.0.0.1:8000/" $S/curl-args'
# The engine's unix socket: where only the engine can be. With it there the
# gate must ask THERE and nowhere else -- port 8000 answers for anyone.
ENGINE_SOCKET=yes gate 1 no
check "engine socket there: the gate asks on the socket" 'grep -q -- "--unix-socket /tmp/gate.sock http://localhost/api/v1/rpc" $S/curl-args'
no    "...and never on port 8000"                 'grep -q "127.0.0.1" $S/curl-args'
check "...and opens the panel"                    'grep -qx -- "--user start p4wnp1_panel.service" $S/calls'
no    "...counting any HTTP answer, 401 included (no -f)" 'grep -q -- "-s*f" $S/curl-args'
ENGINE_SOCKET=yes gate "" no
check "socket there but silent: the launcher is left alone, after 10 tries" '[ "$(cat $S/curls)" -eq 10 ] && ! grep -q "p4wnp1_panel.service" $S/calls'
no    "...without once trying port 8000"          'grep -q "127.0.0.1" $S/curl-args'
check "the gate's socket is the one the engine makes" 'grep -q "ENGINE_SOCKET=\${P4WNP1_GATE_SOCKET:-$(cat /usr/lib/p4wnp1-aloa/api-socket)}" $G'
gate 5 no
check "engine up on the 5th try: it waited, then opened it" '[ "$(wc -l <$S/sleeps)" -eq 4 ] && grep -qx -- "--user start p4wnp1_panel.service" $S/calls'
check "...in half-second steps"                   '[ "$(sort -u $S/sleeps)" = 0.5 ]'
check "...asking about the engine only once"      '[ "$(grep -c "is-active P4wnP1.service" $S/calls)" -eq 1 ]'
gate 5 no inactive enabled
check "engine enabled but not up yet: it waits"   'grep -qx -- "--user start p4wnp1_panel.service" $S/calls'
gate "" no
no    "engine running but silent: the launcher is left alone" 'grep -q -- "APPLaunch" $S/calls || grep -q "p4wnp1_panel.service" $S/calls'
check "...after 10 tries, and it says so"         '[ "$(cat $S/curls)" -eq 10 ] && grep -q "10 tries" $S/out'
check "...and the unit does not fail"             '[ "$(cat $S/rc)" -eq 0 ]'
for st in failed/enabled inactive/disabled inactive/masked; do
    gate "" no "${st%/*}" "${st#*/}"
    check "engine $st: the launcher opens at once" '[ "$(cat $S/curls)" -eq 1 ] && [ ! -e $S/sleeps ] && ! grep -q -- "--user" $S/calls && [ "$(cat $S/rc)" -eq 0 ]'
done
check "...and it says why"                        'grep -q "inactive (masked)" $S/out'
gate 1 yes
no    "a panel the owner opened is left alone"    'grep -q -- "--user" $S/calls'
check "...and it says so"                         'grep -q "already open" $S/out'
gate 1 no active enabled yes
check "the panel fails to start: the launcher comes back" 'grep -qx -- "--user --no-block start APPLaunch.service" $S/calls'
check "...without waiting on itself, and says so" '[ "$(cat $S/rc)" -eq 0 ] && grep -q "did not start" $S/out'
mv /usr/bin/p4wnp1_panel /usr/bin/p4wnp1_panel.away
gate 1 no
mv /usr/bin/p4wnp1_panel.away /usr/bin/p4wnp1_panel
no    "no panel installed: the gate touches nothing" '[ -e $S/curls ] || [ -e $S/calls ]'
check "...and says so"                            'grep -q "not installed" $S/out'

# The boot splash. The image's fb_load keeps the display until APPLaunch runs,
# so with the launcher skipped the panel drew behind the logo forever (the
# device, 2026-12-06). The gate ends it once the panel has drawn, and when it
# cannot, opens the launcher, which ends it by itself.
STOP="--no-ask-password stop fb_load.service"
check "cmp is here for the frame check (diffutils is essential)" 'command -v cmp'
check "polkit lets the sudo group stop the splash" 'awk "/lookup\\(\"unit\"\\) == \"fb_load.service\"/,/return/" $R | grep -q "lookup(\"verb\") == \"stop\"" && awk "/lookup\\(\"unit\"\\) == \"fb_load.service\"/,/return/" $R | grep -q "isInGroup(\"sudo\")"'
no    "...and never start it"                     'awk "/lookup\\(\"unit\"\\) == \"fb_load.service\"/,/return/" $R | grep -q "\"start\""'
gate 1 no
check "no splash on screen: the gate only asks"   'grep -qx "show -p SubState --value fb_load.service" $S/calls'
no    "...and stops nothing"                      'grep -q "stop fb_load" $S/calls'
SPLASH_STATE=running FRAME=drawn gate 1 no
check "splash up: it is stopped once the panel runs" '[ "$(line "--user start p4wnp1_panel.service")" -lt "$(line "$STOP")" ]'
check "...at once when the panel has drawn"       '[ ! -e $S/sleeps ] && [ "$(cat $S/rc)" -eq 0 ]'
no    "...and the panel stays"                    'grep -q -- "--user stop p4wnp1_panel.service" $S/calls || grep -q -- "--no-block start APPLaunch" $S/calls'
SPLASH_STATE=running DRAW_AT=3 gate 1 no
check "a panel still drawing: it waits for the first frame" '[ "$(wc -l <$S/sleeps)" -eq 3 ] && [ "$(sort -u $S/sleeps)" = 0.1 ] && grep -qx -- "$STOP" $S/calls'
SPLASH_STATE=running gate 1 no
check "a panel that never draws: the splash goes after 5 s" '[ "$(wc -l <$S/sleeps)" -eq 50 ] && grep -qx -- "$STOP" $S/calls'
SPLASH_STATE=running FRAME=missing gate 1 no
check "an unreadable framebuffer: no wait, the splash goes" '[ ! -e $S/sleeps ] && grep -qx -- "$STOP" $S/calls'
SPLASH_STATE=running FRAME=drawn SPLASH_STOP=fails gate 1 no
check "the splash cannot be stopped: the panel closes" '[ "$(line "$STOP")" -lt "$(line "--user stop p4wnp1_panel.service")" ]'
check "...and the launcher opens, which ends the splash" '[ "$(line "--user stop p4wnp1_panel.service")" -lt "$(line "--user --no-block start APPLaunch.service")" ]'
check "...without failing the unit, and it says why" '[ "$(cat $S/rc)" -eq 0 ] && grep -q "could not stop the boot splash" $S/out'
SPLASH_STATE=running gate 1 no active enabled yes
no    "the panel fails to start: the splash is left to the launcher" 'grep -q "stop fb_load" $S/calls'
SPLASH_STATE=running gate "" no
no    "the engine is silent: the splash is left to the launcher" 'grep -q "fb_load" $S/calls'

# Brightness. APPLaunch restores the saved brightness as it starts (the boot
# default is 75 of 100); with the launcher skipped the gate does it instead.
gate 1 no
check "the panel opens at full brightness when none is saved" '[ "$(cat $S/bl-at-panel)" = 100 ]'
SAVED_BL=40 gate 1 no
check "...or at the brightness the owner saved"   '[ "$(cat $S/bl-at-panel)" = 40 ]'
SAVED_BL=0 gate 1 no
check "...never at a saved 0, a dark screen"      '[ "$(cat $S/bl-at-panel)" = 100 ]'
SAVED_BL=250 gate 1 no
check "...nor above the maximum"                  '[ "$(cat $S/bl-at-panel)" = 100 ]'
SAVED_BL=40 gate "" no
check "the launcher, left to open, sets its own"  '[ "$(cat /tmp/gate-bl/brightness)" = 75 ]'
NO_BL=yes gate 1 no
check "no backlight: the panel still opens"       'grep -qx -- "--user start p4wnp1_panel.service" $S/calls && [ "$(cat $S/rc)" -eq 0 ]'
for f in $STANDIN; do rm -f "$f"; done
rmdir /usr/lib/p4wnp1_panel 2>/dev/null || true
rm -rf "$FB" "$S" /tmp/gate-fb /tmp/gate-bl /tmp/gate-home


echo
echo "== the panel handoff: sudo group only, and never root on a user's path =="
# The handoff runs as root on files inside each user's ~/.config. It used to
# shred a symlinked firstrun-creds' TARGET (/etc/shadow), plant a token through
# a symlinked config dir, and hang on a FIFO; and it gave the admin token to
# every account. Each attack is staged by the user it belongs to.
HO=/usr/lib/p4wnp1-aloa/panel-handoff
useradd -m -u 1500 -G sudo owner  2>/dev/null || true
useradd -m -u 1501 guest          2>/dev/null || true
useradd -m -u 1502 -G sudo second 2>/dev/null || true
as() { u="$1"; shift; runuser -u "$u" -- sh -c "$*"; }
# Homes are written ~user, not spelled out: scan-privacy.sh treats any literal
# home path as personal, and these accounts exist only in this container.
P=.config/p4wnp1_panel
mkdir -p /run/p4wnp1 && ( umask 077; echo tok-1 > /run/p4wnp1/panel.token; echo full-power > /run/p4wnp1/local.token )
( umask 077; printf 'web_user=admin\nweb_pass=Sekrit1\nerase=/root/erase-me\n' > /var/lib/p4wnp1/firstboot-creds )
echo plaintext > /root/erase-me
timeout 60 "$HO"
check "token reaches the sudo user"        'grep -qx tok-1 ~owner/$P/token'
no    "...the PANEL token, never local.token" 'grep -q full-power ~owner/$P/token'
check "...0600, owned by them"             '[ "$(stat -c %a:%U ~owner/$P/token)" = 600:owner ]'
check "config dir is theirs, 0700"         '[ "$(stat -c %a:%U ~owner/$P)" = 700:owner ]'
check "first-run creds copied down, 0600"  'grep -q web_pass=Sekrit1 ~owner/$P/firstrun-creds && [ "$(stat -c %a:%U ~owner/$P/firstrun-creds)" = 600:owner ]'
no    "...without root's erase= list"      'grep -q erase= ~owner/$P/firstrun-creds'
no    "a non-sudo account gets no token"   '[ -e ~guest/$P/token ]'
no    "...and no first-run password"       '[ -e ~guest/$P/firstrun-creds ]'
echo tok-2 > /run/p4wnp1/panel.token
timeout 60 "$HO"
check "a rotated token is mirrored"        'grep -qx tok-2 ~owner/$P/token'
# A non-sudo account cannot acknowledge (erase) the owner's password.
as guest "mkdir -p ~/$P && touch ~/$P/firstrun-ack"
timeout 60 "$HO"
check "a non-sudo ack erases nothing"      '[ -f /var/lib/p4wnp1/firstboot-creds ] && [ -f /root/erase-me ]'
# A sudo user's ack, with firstrun-creds a symlink to a root-only file.
echo precious > /etc/victim && chmod 600 /etc/victim
as second "mkdir -p ~/$P && ln -sf /etc/victim ~/$P/firstrun-creds && touch ~/$P/firstrun-ack"
timeout 60 "$HO"
check "a symlinked copy's TARGET survives" 'grep -qx precious /etc/victim'
no    "...the link itself is gone"         '[ -L ~second/$P/firstrun-creds ]'
no    "the ack marker is removed"          '[ -e ~second/$P/firstrun-ack ]'
no    "root's original is erased"          '[ -e /var/lib/p4wnp1/firstboot-creds ]'
no    "...and every erase= path"           '[ -e /root/erase-me ]'
no    "other users' copies go with it"     '[ -e ~owner/$P/firstrun-creds ]'
check "the token stays"                    'grep -qx tok-2 ~owner/$P/token'
# The config dir a symlink into a root directory: no token planted there.
mkdir -p /etc/victim.d
as second "rm -rf ~/$P && ln -s /etc/victim.d ~/$P"
timeout 60 "$HO"
check "nothing planted through a symlinked dir" '[ -z "$(ls -A /etc/victim.d)" ]'
# FIFOs where the handoff reads and erases: one user cannot stall the unit.
( umask 077; printf 'web_user=admin\nweb_pass=Again2\n' > /var/lib/p4wnp1/firstboot-creds )
as owner "rm -f ~/$P/token ~/$P/firstrun-creds && mkfifo ~/$P/token ~/$P/firstrun-creds && touch ~/$P/firstrun-ack"
T0=$(date +%s); timeout 120 "$HO"; HO_RC=$?; T1=$(date +%s)
check "FIFOs do not hang the handoff"      '[ "$HO_RC" -eq 0 ] && [ $((T1 - T0)) -lt 30 ]'
check "the token replaced the FIFO"        '[ -f ~owner/$P/token ] && grep -qx tok-2 ~owner/$P/token'
as second "rm -f ~/$P"

echo
echo "== first boot on a package install leaves the OS alone =="
# The helper used to treat every install like our flashed image: a new root
# password and new SSH host keys. On a CardputerZero that the owner set up, the
# first thing they met was ssh refusing a "changed" host key. So: give root a
# password and the OS a host key, run the helper exactly as its unit does, and
# compare. Then the positive control -- the image path still rotates both --
# so these checks are known to be able to fail.
apt-get install -y -qq --no-install-recommends openssh-client >/dev/null 2>&1 || true
FB=/usr/local/P4wnP1/scripts/firstboot-secure-defaults.sh
if [ -x "$FB" ] && command -v ssh-keygen >/dev/null 2>&1; then
    echo 'root:owner-chose-this' | chpasswd
    mkdir -p /etc/ssh /boot/firmware
    rm -f /etc/ssh/ssh_host_*
    ssh-keygen -q -t ed25519 -N '' -f /etc/ssh/ssh_host_ed25519_key
    echo 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIExampleOnlyNotARealKey owner' > /boot/firmware/authorized_keys
    ROOT_BEFORE=$(getent shadow root | cut -d: -f2)
    KEY_BEFORE=$(sha256sum /etc/ssh/ssh_host_ed25519_key | cut -d' ' -f1)
    rm -f /var/lib/p4wnp1/firstboot.done
    "$FB" >/tmp/fb.log 2>&1; FB_RC=$?
    check "helper succeeds on a package install"  '[ "$FB_RC" = 0 ]'
    check "root password UNCHANGED"               '[ "$(getent shadow root | cut -d: -f2)" = "$ROOT_BEFORE" ]'
    check "SSH host key UNCHANGED"                '[ "$(sha256sum /etc/ssh/ssh_host_ed25519_key | cut -d" " -f1)" = "$KEY_BEFORE" ]'
    no    "no operator account conjured"          'id -u p4wnp1'
    no    "nothing written to the boot partition" 'ls /boot/firmware | grep -qv "^authorized_keys$"'
    check "web console admin still created"       '[ -s /etc/p4wnp1/auth.json ] && [ "$(stat -c %a /etc/p4wnp1/auth.json)" = 600 ]'
    check "credentials file says accounts untouched" 'grep -q "accounts: UNCHANGED" /root/INITIAL_CREDENTIALS.txt'
    no    "credentials file makes no root-password claim" 'grep -q "SSH root password:" /root/INITIAL_CREDENTIALS.txt'
    check "flag written, so it runs once"         '[ -f /var/lib/p4wnp1/firstboot.done ]'
    [ "$FB_RC" = 0 ] || tail -20 /tmp/fb.log

    # Positive control: the image path (P4WNP1_PACKAGED=0) must still rotate.
    rm -f /var/lib/p4wnp1/firstboot.done /root/INITIAL_CREDENTIALS.txt
    P4WNP1_PACKAGED=0 "$FB" >/tmp/fb-image.log 2>&1
    check "control: image path DOES rotate root"  '[ "$(getent shadow root | cut -d: -f2)" != "$ROOT_BEFORE" ]'
    check "control: image path DOES replace keys" '[ "$(sha256sum /etc/ssh/ssh_host_ed25519_key | cut -d" " -f1)" != "$KEY_BEFORE" ]'
    rm -f /boot/firmware/SETUP-COMPLETE.txt /boot/firmware/DO-NOT-POWER-OFF.txt /boot/firmware/authorized_keys
else
    skip "first boot leaves the OS alone" "helper or ssh-keygen missing in this image"
fi

case "$NM_STATE" in
  ready)
    NM_AFTER=$(systemctl is-enabled NetworkManager 2>/dev/null || echo unknown)
    if [ "$NM_BEFORE" = "$NM_AFTER" ]; then
        ok "NetworkManager enablement UNCHANGED by install (still $NM_AFTER)"
    else
        bad "NetworkManager went '$NM_BEFORE' -> '$NM_AFTER': the installer seized networking"
    fi
    # And the positive control, so the check above is known to be capable of
    # firing: disabling it by hand must be visible to the same measurement.
    systemctl disable NetworkManager >/dev/null 2>&1 || true
    NM_PROOF=$(systemctl is-enabled NetworkManager 2>/dev/null || echo unknown)
    if [ "$NM_PROOF" != "$NM_AFTER" ]; then
        ok "the measurement can detect a disable (saw '$NM_PROOF')"
    else
        bad "disabling NetworkManager did not change the reading -- this check cannot fail"
    fi
    systemctl enable NetworkManager >/dev/null 2>&1 || true
    ;;
  *)
    skip "NetworkManager left alone by install" "no usable systemctl/NM in this image: $NM_STATE"
    ;;
esac

echo
echo "== operator writes their own work, then upgrades =="
echo 'return "mine";' > /var/lib/p4wnp1/HIDScripts/my-payload.js
mkdir -p /var/lib/p4wnp1/store && echo 'my templates' > /var/lib/p4wnp1/store/precious.db
( umask 077; echo '# operator edit' > /etc/p4wnp1/initial.conf )
echo 'written by the host' > /var/lib/p4wnp1/ums/flashdrive/P4wnP1-drive.bin
apt-get install -y -qq --reinstall "$DEB" >/tmp/up.log 2>&1 || { echo "REINSTALL FAILED"; tail -20 /tmp/up.log; }

check "operator payload survived upgrade"  '[ -f /var/lib/p4wnp1/HIDScripts/my-payload.js ]'
check "operator store/ untouched"          'grep -q "my templates" /var/lib/p4wnp1/store/precious.db'
check "an operator's initial.conf is kept" 'grep -q "operator edit" /etc/p4wnp1/initial.conf'
# The drive is the HOST's data once it has been plugged in: never remade.
check "starter drive not remade on upgrade" 'grep -q "written by the host" /var/lib/p4wnp1/ums/flashdrive/P4wnP1-drive.bin'
check "shipped payloads still refreshed"   '[ -f /var/lib/p4wnp1/HIDScripts/mac-01-hello.js ]'

echo
echo "== remove: the operator's work must stay =="
apt-get remove -y -qq p4wnp1-aloa >/tmp/rm.log 2>&1 || { echo "REMOVE FAILED"; tail -20 /tmp/rm.log; }

no    "binary gone"                        '[ -e /usr/local/bin/P4wnP1_service ]'
no    "symlink gone"                       '[ -e /usr/local/P4wnP1 ]'
check "LIVE TREE SURVIVED remove"          '[ -d /var/lib/p4wnp1 ]'
check "operator payload survived remove"   '[ -f /var/lib/p4wnp1/HIDScripts/my-payload.js ]'
check "operator store/ survived remove"    'grep -q "my templates" /var/lib/p4wnp1/store/precious.db'

echo
echo "== purge: now it goes =="
# What first boot writes on a device, so purge is tested against it.
for f in auth.json generated-ap.psk generated-bt.pin; do echo secret > /etc/p4wnp1/$f; done
# ...and what purge used to leave: a crashed write's .tmp, the hotspot override,
# first boot's plaintext report, the updater's snapshots, and the copies the
# handoff gave each user (older releases gave them to non-sudo users too).
for f in generated-ap.psk.tmp generated-bt.pin.tmp .auth-123.json.tmp sharehotspot.conf; do echo secret > /etc/p4wnp1/$f; done
echo 'Password: x' > /root/INITIAL_CREDENTIALS.txt
mkdir -p /var/backups/p4wnp1/20260101T000000Z && echo old > /var/backups/p4wnp1/20260101T000000Z/VERSION
for u in owner guest; do
    as "$u" "mkdir -p ~/$P && echo tok > ~/$P/token && echo web_pass=x > ~/$P/firstrun-creds && echo mine > ~/$P/settings.conf"
done
echo precious2 > /etc/victim2 && chmod 600 /etc/victim2
as guest "rm -f ~/$P/firstrun-creds && ln -s /etc/victim2 ~/$P/firstrun-creds"
apt-get purge -y -qq p4wnp1-aloa >/tmp/pg.log 2>&1 || { echo "PURGE FAILED"; tail -20 /tmp/pg.log; }

no    "live tree removed by purge"         '[ -d /var/lib/p4wnp1 ]'
no    "credentials removed by purge"       '[ -f /etc/p4wnp1/initial.conf ]'
no    "generated secrets removed by purge" '[ -e /etc/p4wnp1/auth.json ] || [ -e /etc/p4wnp1/generated-ap.psk ] || [ -e /etc/p4wnp1/generated-bt.pin ]'
no    "so /etc/p4wnp1 itself is gone"       '[ -e /etc/p4wnp1 ]'
no    "first boot's plaintext report gone" '[ -e /root/INITIAL_CREDENTIALS.txt ]'
no    "updater snapshots gone"             '[ -e /var/backups/p4wnp1 ]'
no    "every user's token gone"            '[ -e ~owner/$P/token ] || [ -e ~guest/$P/token ]'
no    "every user's first-run copy gone"   '[ -e ~owner/$P/firstrun-creds ] || [ -L ~guest/$P/firstrun-creds ]'
check "...through a symlink, the target kept" 'grep -qx precious2 /etc/victim2'
check "the panel's own settings kept"      'grep -qx mine ~owner/$P/settings.conf'
check "root filesystem still intact"       '[ -d /usr ] && [ -d /etc ] && [ -d /var ]'

echo
echo "== the panel's Uninstall button: the job it starts =="
apt-get install -y -qq "$DEB" >/tmp/re.log 2>&1 || { echo "REINSTALL FAILED"; tail -20 /tmp/re.log; }
check "uninstaller shipped"                '[ -x /usr/lib/p4wnp1-aloa/uninstall ]'
check "its unit shipped"                   '[ -f /usr/lib/systemd/system/p4wnp1_panel-uninstall.service ]'
check "polkit lets the panel start it"     'grep -q p4wnp1_panel-uninstall.service /usr/share/polkit-1/rules.d/60-p4wnp1-panel.rules'
useradd -m -u 1500 -G sudo owner 2>/dev/null || true
# Made by the user, as on the device (the uninstaller removes it AS them).
as owner "mkdir -p ~/$P ~/.config/systemd/user ~/keep && echo tok > ~/$P/token &&
          ln -sf /dev/null ~/.config/systemd/user/p4wnp1_panel-gate.timer && echo mine > ~/keep/notes.txt"
# A user whose ~/.config is a link to a root directory holding a p4wnp1_panel:
# a root rm -rf deleted it.
mkdir -p /etc/victim-cfg/p4wnp1_panel && echo precious3 > /etc/victim-cfg/p4wnp1_panel/keep
as second "rm -rf ~/.config && ln -s /etc/victim-cfg ~/.config"
for f in auth.json generated-ap.psk generated-bt.pin; do echo secret > /etc/p4wnp1/$f; done
# The hotspot helper's runtime state (share-hotspot.sh RUN_DIR). The
# uninstaller named /run/p4wnp1-panel, so this survived to the next reboot.
mkdir -p /run/p4wnp1_panel && echo lease > /run/p4wnp1_panel/sharehotspot-dnsmasq.leases
# The whole path, hand-off included. This container has no systemd, so a
# stand-in systemd-run does what the real one does on the device: it refuses
# to EXEC anything stored on /run, which is mounted noexec there. The first
# version started its /run copy directly; the device refused it and nothing
# was removed, while this test (which skipped the hand-off) passed.
mkdir -p /tmp/fakebin
cat > /tmp/fakebin/systemd-run <<'FAKE'
#!/bin/sh
while [ $# -gt 0 ]; do
    case "$1" in
        -p|--property) shift 2 ;;
        -*) shift ;;
        *) break ;;
    esac
done
case "$1" in
    /run/*) echo "fake systemd-run: $1: Permission denied (noexec)" >&2; exit 1 ;;
esac
"$@"
FAKE
chmod +x /tmp/fakebin/systemd-run
PATH=/tmp/fakebin:$PATH /usr/lib/p4wnp1-aloa/uninstall; handoff_rc=$?
check "the hand-off succeeded"             '[ "$handoff_rc" -eq 0 ]'
check "the hand-off was logged"            'grep -q "handing off" /var/log/p4wnp1-uninstall.log'
no    "the copy on /run was cleaned up"    '[ -e /run/p4wnp1-uninstall.sh ]'
check "engine purged"                      '! dpkg-query -W -f="\${db:Status-Status}" p4wnp1-aloa 2>/dev/null | grep -qv not-installed'
no    "live tree gone"                     '[ -d /var/lib/p4wnp1 ]'
no    "every generated secret gone"        '[ -e /etc/p4wnp1/auth.json ] || [ -e /etc/p4wnp1/initial.conf ] || [ -e /etc/p4wnp1/generated-ap.psk ]'
no    "the owner's panel state gone"       '[ -e ~owner/.config/p4wnp1_panel ]'
no    "the Auto-start mask gone"           '[ -L ~owner/.config/systemd/user/p4wnp1_panel-gate.timer ]'
check "the owner's other files untouched"  'grep -q mine ~owner/keep/notes.txt'
check "a symlinked ~/.config's target kept" 'grep -qx precious3 /etc/victim-cfg/p4wnp1_panel/keep'
no    "the hotspot's runtime state gone"   '[ -e /run/p4wnp1_panel ]'
check "it wrote a log"                     'grep -q "done ==" /var/log/p4wnp1-uninstall.log'

echo
echo "---- $PASS passed, $FAIL failed, $SKIP skipped ----"
[ "$FAIL" -eq 0 ]
SCRIPT
