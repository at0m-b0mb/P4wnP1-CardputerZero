#!/bin/sh
# Install the P4wnP1 engine that ships inside this package. Run as root by the
# panel, through `sudo -S` with the password the owner types on its setup
# screen; nothing else runs it.
#
# WHY THE ENGINE TRAVELS INSIDE THE PANEL
#
# The CardputerZero store installs exactly one package and refuses any package
# with a root service, and the engine IS root services (USB gadget, networking).
# So the store package carries the engine .deb as data, and the owner installs
# it from the panel, with their password, after seeing every package it needs.
# Nothing is downloaded but the engine's ordinary Debian dependencies, and only
# when one is missing.
#
# WHAT IT WILL RUN
#
# Only the bundled file, at a fixed path, and only if its SHA-256 matches the
# manifest built with it. No argument picks a file: sudo with a password is
# already root, but this helper must not become a way to install anything else.
#
# OUTPUT
#
# Lines starting "P4 " are for the panel; everything apt says goes to the log.
#   P4 hello                     sudo accepted the password; we are root
#   P4 missing <pkg>...          dependencies not on the device yet
#   P4 step update|install|start
#   P4 dl <percent> <text>       apt's download progress
#   P4 pm <pkg> <percent> <text> apt's install progress, per package
#   P4 done <version>            installed, and the engine is running
#   P4 reboot <version>          installed; it starts after a restart
#   P4 fail <code> <text>        stopped; code is one word the panel explains
set -u
# Root, started from a user's session: nothing of that session is trusted.
# No globbing of anything we expand, a known locale (the failure reasons below
# are matched in English), a known directory, a known PATH.
set -f
export LC_ALL=C LANG=C
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd / || exit 1

DIR=/usr/share/p4wnp1_panel/engine
DEB="$DIR/p4wnp1-aloa.deb"
MANIFEST="$DIR/engine.manifest"
LOG=/var/log/p4wnp1_panel-engine-install.log

say() { printf 'P4 %s\n' "$*"; }
fail() { say fail "$1" "$2"; echo "FAILED: $1 $2" >>"$RUN"; exit 1; }
field() { sed -n "s/^$1=//p" "$MANIFEST" | head -n 1; }

[ "$(id -u)" = 0 ] || { say fail notroot "not running as root"; exit 1; }
say hello
umask 022
# This run's apt output is kept apart (the failure reasons below are read
# from it, never from an older run's lines) and appended to the log at exit.
TMP="$(mktemp -d)" || { say fail tmp "could not make a temporary directory"; exit 1; }
RUN="$TMP/run.log"
echo "=== $(date -Is) engine install from $DEB" >"$RUN"
trap 'cat "$RUN" >>"$LOG" 2>/dev/null; rm -rf "$TMP"' EXIT

[ -f "$DEB" ] && [ -f "$MANIFEST" ] || fail nobundle "the engine is not in this package"
want="$(field sha256)"
have="$(sha256sum "$DEB" | cut -d' ' -f1)"
[ -n "$want" ] && [ "$want" = "$have" ] || fail corrupt "the bundled engine does not match its checksum"
version="$(field version)"

# Which of its dependencies are not here yet. db:Status-Status is "installed"
# for a package that is fully set up and nothing else counts.
# The names come from our own manifest, checked above; they are still held to
# Debian's package-name rule, so nothing in that file reaches apt as an option.
missing=""
for p in $(field depends); do
    case "$p" in
        [a-z0-9]*) ;;
        *) fail corrupt "the engine manifest is not valid" ;;
    esac
    case "$p" in
        *[!a-z0-9+.-]*) fail corrupt "the engine manifest is not valid" ;;
    esac
    s="$(dpkg-query -W -f='${db:Status-Status}' -- "$p" 2>/dev/null || true)"
    [ "$s" = installed ] || missing="$missing $p"
done
say missing$missing

# apt's machine-readable progress goes to fd 3, which is the pipe into the
# loop below; its human output goes to the log. The loop turns status lines
# into P4 lines. The exit code comes back through a file, since /bin/sh has
# no pipefail.
relay() {
    while IFS= read -r line; do
        kind="${line%%:*}"; rest="${line#*:}"
        case "$kind" in
            dlstatus)
                rest="${rest#*:}"; pct="${rest%%:*}"; text="${rest#*:}"
                say dl "${pct%%.*}" "$text" ;;
            pmstatus)
                pkg="${rest%%:*}"; rest="${rest#*:}"; pct="${rest%%:*}"; text="${rest#*:}"
                say pm "$pkg" "${pct%%.*}" "$text" ;;
            pmerror|dlerror)
                echo "apt: $line" >>"$RUN" ;;
        esac
    done
}

APT_OPTS="-o APT::Status-Fd=3 -o Dpkg::Use-Pty=0 -o DPkg::Lock::Timeout=120"

if [ -n "$missing" ]; then
    say step update
    { DEBIAN_FRONTEND=noninteractive apt-get $APT_OPTS update 3>&1 >>"$RUN" 2>&1
      echo $? >"$TMP/rc"; } | relay
    # A failed update is not fatal by itself (one stale mirror), but if the
    # install then cannot find a package, the network is the likely reason.
    [ "$(cat "$TMP/rc")" = 0 ] || echo "apt-get update failed; trying the install anyway" >>"$RUN"
fi

# A run stopped part-way (power, a pulled cable) leaves dpkg asking for
# `dpkg --configure -a`, and apt refuses everything until it is done. Finish
# it first, so Try again works.
#
# Only ever our own package. `dpkg --configure -a` would also run the
# maintainer scripts of whatever else was left half-done, and finishing some
# other package's interrupted install is not what the owner said yes to.
audit="$(dpkg --audit 2>/dev/null || true)"
if [ -n "$audit" ]; then
    others="$(printf '%s\n' "$audit" | awk '/^ [a-z0-9]/ { sub(/:.*/, "", $1); if ($1 != "p4wnp1-aloa") print $1 }')"
    if [ -n "$others" ]; then
        echo "dpkg --audit names other packages:" >>"$RUN"
        printf '%s\n' "$audit" >>"$RUN"
        fail dpkgbroken "another package is half-installed"
    fi
    DEBIAN_FRONTEND=noninteractive dpkg --configure p4wnp1-aloa >>"$RUN" 2>&1 || true
fi

say step install
{ DEBIAN_FRONTEND=noninteractive apt-get $APT_OPTS install -y --no-install-recommends --no-remove \
      "$DEB" 3>&1 >>"$RUN" 2>&1
  echo $? >"$TMP/rc"; } | relay
if [ "$(cat "$TMP/rc")" != 0 ]; then
    if grep -q -E "Could not get lock|is locked by another process" "$RUN"; then
        fail busy "another install is running"
    elif [ -n "$missing" ] && grep -q -E "Temporary failure resolving|Could not resolve|Unable to fetch|Failed to fetch|Unable to locate package" "$RUN"; then
        fail offline "could not download what the engine needs"
    elif grep -q -E "No space left on device" "$RUN"; then
        fail space "the device is out of space"
    fi
    fail apt "the install stopped"
fi

# The engine's own postinst starts it when the USB port is already in gadget
# mode, and runs its first boot (the admin password). Wait for the service a
# little; without a USB gadget controller it waits for a restart instead.
say step start
if [ -z "$(ls -A /sys/class/udc 2>/dev/null)" ]; then
    say reboot "$version"
    exit 0
fi
i=0
while [ $i -lt 30 ]; do
    if systemctl is-active --quiet P4wnP1.service 2>/dev/null; then
        say done "$version"
        exit 0
    fi
    i=$((i + 1)); sleep 1
done
fail nostart "the engine installed but did not start"
