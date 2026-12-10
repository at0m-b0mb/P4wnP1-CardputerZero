#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
#
# test-uninstall-autoboot.sh -- removing P4wnP1 while it is the auto-start app
# must close the panel, switch auto-start off and give the launcher back.
#
#   ./test-uninstall-autoboot.sh            the three scripts, with controls
#   ./test-uninstall-autoboot.sh --full     also a real dpkg purge of both
#                                           packages (needs the built debs and
#                                           network for apt)
#
# THE BUG (reported 2026-12-09, panel 0.9.3-rev1 from the store)
# After an auto-start boot the gate has STOPPED APPLaunch and the panel runs
# under p4wnp1_panel.service, inside launch.sh, which is the only thing that
# starts the launcher again. Uninstall purged the packages; the panel's prerm
# stopped p4wnp1_panel.service, systemd sent SIGTERM to the whole unit, the
# wrapper shell died before restarting the launcher, and nothing else ever
# did. The screen kept the panel's last frame, so the owner power-cycled, and
# a reboot that came before the purge had finished went straight back into
# P4wnP1 because auto-start was still on.
#
# WHAT IT PROVES, AND WHAT IT CANNOT
# Docker has no systemd and no user manager, so `systemctl` is a stand-in that
# keeps each user's unit state in files and records every call with the
# caller's uid. What runs for real: the scripts themselves, runuser, signals
# to a process group (as systemd sends them to a unit), dpkg. Not covered:
# systemd's own job handling, the framebuffer, fb_load, the real launcher. The
# device is still the judge of those.
#
# Every check has a control: the same scenario against a copy of the script
# with the fix taken out must FAIL, or the check proves nothing.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FULL=0
[ "${1:-}" = --full ] && FULL=1
PANEL_DEB="$(ls "$HERE"/app/dist/*_arm64.deb 2>/dev/null | sort -V | tail -1 || true)"
# Newest BUILT, as engine/test-package.sh picks it: sort -V ranks 0.9.4 after
# 0.9.4-1 ('_' sorts after '-'), so it tested the older package.
ENGINE_DEB="${ENGINE_DEB:-$(ls -t "$HERE"/engine/dist/p4wnp1-aloa_*_arm64.deb 2>/dev/null | head -1 || true)}"

docker run --rm --pull=never -i --platform linux/arm64 \
    -e FULL="$FULL" \
    -e PANEL_DEB="${PANEL_DEB#"$HERE"/}" -e ENGINE_DEB="${ENGINE_DEB#"$HERE"/}" \
    -v "$HERE:/src:ro" debian:trixie-slim bash -s <<'SCRIPT'
set -uo pipefail
PASS=0; FAIL=0; SKIP=0
ok()   { PASS=$((PASS+1)); printf '  \033[1;32mPASS\033[0m  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  \033[1;31mFAIL\033[0m  %s\n' "$1"; }
skip() { SKIP=$((SKIP+1)); printf '  \033[1;33mSKIP\033[0m  %s (%s)\n' "$1" "$2"; }
check(){ if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
no()   { if eval "$2" >/dev/null 2>&1; then bad "$1"; else ok "$1"; fi; }

# --- the stand-ins ---------------------------------------------------------
# systemctl: "<uid> <args>" to /tmp/sd/calls; each user's state in
# /tmp/sd/<uid>/<unit>.enabled|.active. Starting a unit makes it active,
# stopping it inactive. Anything else succeeds and does nothing.
FB=/tmp/fakebin; mkdir -p "$FB"
cat >"$FB/systemctl" <<'FAKE'
#!/bin/sh
u=$(id -u); d=/tmp/sd/$u
echo "$u $*" >>/tmp/sd/calls
unit=; for a in "$@"; do case "$a" in *.service|*.timer) unit=$a ;; esac; done
case "$*" in
    *is-enabled*) [ -f "$d/$unit.enabled" ] ;;
    *is-active*)  [ -f "$d/$unit.active" ] ;;
    *" start "*)  touch "$d/$unit.active" ;;
    *" stop "*)   rm -f "$d/$unit.active" ;;
    *) exit 0 ;;
esac
FAKE
chmod 0755 "$FB/systemctl"
export PATH="$FB:$PATH"

useradd -m -u 1000 -G sudo owner 2>/dev/null       # the launcher's user
useradd -m -u 1001 guest 2>/dev/null               # a second login, no launcher
reset_state() {
    rm -rf /tmp/sd; mkdir -p /tmp/sd/0 /tmp/sd/1000 /tmp/sd/1001
    : >/tmp/sd/calls; chmod 0666 /tmp/sd/calls
    chown owner /tmp/sd/1000; chown guest /tmp/sd/1001
    mkdir -p /run/systemd/system /run/user/1000 /run/user/1001
}
calls() { grep -c -- "$1" /tmp/sd/calls; }
first() { grep -n -- "$1" /tmp/sd/calls | head -1 | cut -d: -f1; }

# =========================================================================
echo "== 1. launch.sh: the launcher comes back when the unit is stopped =="
# The panel stand-in ends its loop cleanly on TERM, as the real one does
# (app.cpp on_terminate), after a short pause; on its own it exits 3.
mkdir -p /usr/bin
cat >/usr/bin/p4wnp1_panel <<'FAKE'
#!/bin/sh
[ "${1:-}" = --restore-networking ] && exit 0     # the prerm's call
echo started >/tmp/panel.log
trap 'echo TERM >>/tmp/panel.log; sleep 0.3; echo "panel exited" >>/tmp/sd/calls; exit 0' TERM
[ "${PANEL_EXIT_SOON:-}" = yes ] && { echo "panel exited" >>/tmp/sd/calls; exit 3; }
while :; do sleep 0.1; done
FAKE
chmod 0755 /usr/bin/p4wnp1_panel
apt-get update -qq >/dev/null 2>&1; apt-get install -y -qq procps >/dev/null 2>&1

# run_unit <wrapper> stop|exit: start it as its own process group, the way a
# unit is its own cgroup, and either stop it (TERM to every process in it, as
# systemd's default KillMode does) or let the panel end by itself.
run_unit() {
    reset_state                               # APPLaunch stopped by the gate
    rm -f /tmp/panel.log
    if [ "$2" = exit ]; then export PANEL_EXIT_SOON=yes; else unset PANEL_EXIT_SOON; fi
    setsid sh "$1" & pid=$!
    for _ in $(seq 50); do [ -s /tmp/panel.log ] && break; sleep 0.1; done
    if [ "$2" = stop ]; then
        sleep 0.2
        kill -TERM -- -"$pid" 2>/dev/null
    fi
    wait "$pid"; echo $? >/tmp/rc
}
cp /src/app/packaging/launch.sh /tmp/launch.sh
run_unit /tmp/launch.sh stop
check "stopped unit: the panel got its TERM"            'grep -qx TERM /tmp/panel.log'
check "...and the launcher was started again"           '[ "$(calls "start APPLaunch.service")" -eq 1 ]'
check "...without blocking the stop (--no-block)"       'grep -q -- "--user --no-block start APPLaunch.service" /tmp/sd/calls'
check "...after the panel had finished"                 '[ "$(first "panel exited")" -lt "$(first "start APPLaunch.service")" ]'
check "...with the panel's exit status"                 '[ "$(cat /tmp/rc)" -eq 0 ]'
run_unit /tmp/launch.sh exit
check "panel exits by itself: launcher started again"   'grep -q -- "--user start APPLaunch.service" /tmp/sd/calls'
check "...and its exit status passed on (3)"            '[ "$(cat /tmp/rc)" -eq 3 ]'
# Control: the wrapper without its trap (a TERM kills the shell, as before).
sed '/^trap on_signal/d' /tmp/launch.sh >/tmp/launch-broken.sh
run_unit /tmp/launch-broken.sh stop
check "CONTROL: without the fix the launcher never came back" '[ "$(calls "start APPLaunch.service")" -eq 0 ]'

# =========================================================================
echo
echo "== 2. the panel's prerm on removal =="
prerm() {  # prerm <script> <action>
    sh "$1" "$2" >/tmp/prerm.out 2>&1; echo $? >/tmp/rc
}
autoboot_state() {  # after an auto-start boot: launcher enabled but stopped
    reset_state
    touch /tmp/sd/1000/APPLaunch.service.enabled /tmp/sd/1000/p4wnp1_panel.service.active
}
cp /src/app/packaging/prerm /tmp/prerm
autoboot_state; prerm /tmp/prerm remove
check "it succeeded"                                     '[ "$(cat /tmp/rc)" -eq 0 ]'
check "auto-start disabled globally"                     'grep -qx "0 --global disable p4wnp1_panel-gate.timer" /tmp/sd/calls'
check "the auto-started panel stopped, as its user"      'grep -qx "1000 --user stop p4wnp1_panel.service" /tmp/sd/calls'
check "the owner's launcher started again"               'grep -qx "1000 --user --no-block start APPLaunch.service" /tmp/sd/calls'
check "...after the panel was stopped"                   '[ "$(first "1000 --user stop p4wnp1_panel.service")" -lt "$(first "1000 --user --no-block start APPLaunch")" ]'
no    "a user with no launcher of their own got none"    'grep -q "^1001 .*start APPLaunch" /tmp/sd/calls'
# Opened from the launcher's menu: the launcher is running, leave it alone.
autoboot_state; touch /tmp/sd/1000/APPLaunch.service.active; prerm /tmp/prerm remove
no    "launcher already running: not started twice"      'grep -q "start APPLaunch" /tmp/sd/calls'
autoboot_state; prerm /tmp/prerm upgrade
no    "an upgrade leaves the session alone"              'grep -q -- "--user" /tmp/sd/calls'
# Control: the prerm without the launcher block.
sed 's/--no-block start APPLaunch.service/--no-block status APPLaunch.service/' \
    /tmp/prerm >/tmp/prerm-broken
autoboot_state; prerm /tmp/prerm-broken remove
check "CONTROL: the broken copy still parses and runs"   '[ "$(cat /tmp/rc)" -eq 0 ] && grep -q "1000 --user stop p4wnp1_panel.service" /tmp/sd/calls'
check "CONTROL: without the fix the launcher stayed down" '! grep -q "start APPLaunch" /tmp/sd/calls'

# =========================================================================
echo
echo "== 3. uninstall.sh: auto-start off first, launcher back at the end =="
# dpkg-query reports both packages installed; apt-get only records the purge
# (APT_FAILS makes it fail, as a purge cut short would).
cat >"$FB/dpkg-query" <<'FAKE'
#!/bin/sh
printf installed
FAKE
cat >"$FB/apt-get" <<'FAKE'
#!/bin/sh
echo "0 APT $*" >>/tmp/sd/calls
[ -z "${APT_FAILS:-}" ]
FAKE
cat >"$FB/dpkg" <<'FAKE'
#!/bin/sh
echo "0 DPKG $*" >>/tmp/sd/calls
[ -z "${APT_FAILS:-}" ]
FAKE
chmod 0755 "$FB"/dpkg-query "$FB"/apt-get "$FB"/dpkg
uninstall() {  # uninstall <script>: the detached half, from a copy (it deletes itself)
    cp "$1" /tmp/u.sh; rm -f /var/log/p4wnp1-uninstall.log
    sh /tmp/u.sh --detached; echo $? >/tmp/rc
}
autoboot_state; uninstall /src/engine/panel-support/uninstall.sh
check "auto-start switched off"                          'grep -qx "0 --global disable p4wnp1_panel-gate.timer" /tmp/sd/calls'
check "...BEFORE the purge"                              '[ "$(first "global disable p4wnp1_panel-gate")" -lt "$(first "0 APT purge")" ]'
check "the owner's launcher reopened after the purge"    '[ "$(first "0 APT purge")" -lt "$(first "1000 --user --no-block start APPLaunch")" ]'
check "...and the log says so"                           'grep -q "reopened the launcher for owner" /var/log/p4wnp1-uninstall.log'
no    "no launcher for the account without one"          'grep -q "^1001 .*start APPLaunch" /tmp/sd/calls'
autoboot_state; APT_FAILS=1 uninstall /src/engine/panel-support/uninstall.sh
check "purge fails: auto-start is still off"             'grep -qx "0 --global disable p4wnp1_panel-gate.timer" /tmp/sd/calls'
check "...and the launcher still comes back"             'grep -q "^1000 --user --no-block start APPLaunch" /tmp/sd/calls'
autoboot_state; touch /tmp/sd/1000/APPLaunch.service.active; uninstall /src/engine/panel-support/uninstall.sh
no    "launcher already running: left alone"             'grep -q "start APPLaunch" /tmp/sd/calls'
# Control: without the two additions.
sed -e 's/--global disable p4wnp1_panel-gate.timer/--global status p4wnp1_panel-gate.timer/' \
    -e 's/--no-block start APPLaunch.service/--no-block status APPLaunch.service/' \
    /src/engine/panel-support/uninstall.sh >/tmp/uninstall-broken.sh
autoboot_state; APT_FAILS=1 uninstall /tmp/uninstall-broken.sh
check "CONTROL: the broken copy still runs the purge"    'grep -q "0 APT purge" /tmp/sd/calls'
check "CONTROL: without the fix a cut-short purge left auto-start on" '! grep -q "global disable" /tmp/sd/calls'
check "CONTROL: ...and the launcher down"                '! grep -q "start APPLaunch" /tmp/sd/calls'
rm -f "$FB"/dpkg-query "$FB"/apt-get "$FB"/dpkg

# =========================================================================
echo
echo "== 4. the real thing: both packages purged by dpkg through Uninstall =="
if [ "$FULL" != 1 ]; then
    skip "real purge of both packages" "run with --full"
elif [ ! -f "/src/$PANEL_DEB" ] || [ ! -f "/src/$ENGINE_DEB" ]; then
    skip "real purge of both packages" "no built debs in app/dist and engine/dist"
else
    rm -f /usr/bin/p4wnp1_panel
    # The released debs, with this tree's scripts put in: the panel's prerm
    # and wrapper repacked into its deb, the uninstaller swapped in after.
    mkdir -p /tmp/deb && cd /tmp/deb
    dpkg-deb -R "/src/$PANEL_DEB" panel
    cp /src/app/packaging/prerm panel/DEBIAN/prerm
    cp /src/app/packaging/launch.sh panel/usr/lib/p4wnp1_panel/launch
    dpkg-deb -b panel panel.deb >/dev/null
    rm -rf /run/systemd/system        # no "running systemd" while installing
    PATH=${PATH#"$FB:"} apt-get install -y -qq ./panel.deb "/src/$ENGINE_DEB" >/tmp/inst.log 2>&1 ||
        { echo "INSTALL FAILED"; tail -20 /tmp/inst.log; }
    check "both packages installed"                      '[ "$(dpkg-query -W -f="\${Status}\n" p4wnp1-panel p4wnp1-aloa | grep -c "install ok installed")" -eq 2 ]'
    check "the installed prerm is this tree's"           'cmp -s /src/app/packaging/prerm /var/lib/dpkg/info/p4wnp1-panel.prerm'
    install -m 0755 /src/engine/panel-support/uninstall.sh /usr/lib/p4wnp1-aloa/uninstall
    # apt runs maintainer scripts with its own PATH (DPkg::Path, no
    # /tmp/fakebin), so the stand-in has to BE /usr/bin/systemctl for the
    # purge. The first run of this test missed that: the prerm talked to the
    # real systemctl, which has no bus here, and the checks below caught it.
    [ -e /usr/bin/systemctl ] && mv /usr/bin/systemctl /usr/bin/systemctl.real
    install -m 0755 "$FB/systemctl" /usr/bin/systemctl
    # The device after an auto-start boot: the launcher enabled but stopped,
    # the panel's unit running, a running user manager, a systemd host.
    autoboot_state
    # The fake systemd-run from engine/test-package.sh: refuses to EXEC from
    # /run (noexec on the device), runs anything else in the foreground.
    cat >"$FB/systemd-run" <<'FAKE'
#!/bin/sh
while [ $# -gt 0 ]; do
    case "$1" in -p|--property) shift 2 ;; -*) shift ;; *) break ;; esac
done
case "$1" in /run/*) echo "noexec" >&2; exit 1 ;; esac
"$@"
FAKE
    chmod 0755 "$FB/systemd-run"
    /usr/lib/p4wnp1-aloa/uninstall; echo $? >/tmp/rc
    check "Uninstall handed off and returned 0"          '[ "$(cat /tmp/rc)" -eq 0 ]'
    check "both packages purged"                         '! dpkg-query -W -f="\${db:Status-Status}\n" p4wnp1-panel p4wnp1-aloa 2>/dev/null | grep -qv not-installed'
    check "auto-start off before dpkg ran"               '[ "$(first "global disable p4wnp1_panel-gate")" -lt "$(first "1000 --user stop p4wnp1_panel.service")" ]'
    check "the panel's prerm stopped the auto-started panel" 'grep -qx "1000 --user stop p4wnp1_panel.service" /tmp/sd/calls'
    check "the owner's launcher was started again"       'grep -q "^1000 --user --no-block start APPLaunch.service" /tmp/sd/calls'
    check "...once (the uninstaller found it running)"   '[ "$(calls "start APPLaunch.service")" -eq 1 ]'
    no    "no launcher for the account without one"      'grep -q "^1001 .*start APPLaunch" /tmp/sd/calls'
    no    "the panel binary is gone"                     '[ -e /usr/bin/p4wnp1_panel ]'
    no    "the auto-start units are gone"                '[ -e /usr/lib/systemd/user/p4wnp1_panel-gate.timer ] || [ -e /usr/lib/systemd/user/p4wnp1_panel.service ]'
    no    "no global auto-start link left"               '[ -e /etc/systemd/user/default.target.wants/p4wnp1_panel-gate.timer ]'
    check "the log ends cleanly"                         'grep -q "done ==" /var/log/p4wnp1-uninstall.log'
    echo "  --- /var/log/p4wnp1-uninstall.log ---"
    sed 's/^/  | /' /var/log/p4wnp1-uninstall.log | grep -v "^  | $" | tail -25
fi

echo
echo "---- $PASS passed, $FAIL failed, $SKIP skipped ----"
[ "$FAIL" -eq 0 ]
SCRIPT
