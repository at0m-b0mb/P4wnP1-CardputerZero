#!/bin/sh
# uninstall -- put the CardputerZero back the way it was before P4wnP1.
#
# Started ONLY through p4wnp1_panel-uninstall.service, which the panel may
# start (polkit grants the sudo group `start` on that one unit, nothing else).
# There is no argument: the panel cannot pass anything to root, it can only
# ask for this whole, fixed job to run.
#
# WHAT IT REMOVES
#   * both packages, PURGED: p4wnp1-panel and p4wnp1-aloa. Purge stops the
#     service, the hotspot and the gadget, hands NetworkManager back if the
#     panel had borrowed it (prerm), and deletes /var/lib/p4wnp1 and every
#     generated secret in /etc/p4wnp1 (postrm).
#   * each user's panel state: ~/.config/p4wnp1_panel (token, settings, a
#     first-run password that was never acknowledged) and the Auto-start mask.
#   * the USB gadget the engine built in configfs (unbound first, then taken
#     apart), and the engine's usbeth bridge.
#   * auto-start, as the very first step, so the next boot opens the launcher
#     even if the removal is interrupted.
#
# WHAT IT RESTORES
#   * the launcher (APPLaunch), which an auto-start boot stopped: the panel's
#     prerm starts it again, and this checks at the end.
#
# WHAT IT LEAVES
#   * libraries apt installed for us (hostapd, dnsmasq-base, ...). They are
#     ordinary Debian packages other apps may use; `apt autoremove` would also
#     take anything else that happens to be unneeded, which is the owner's
#     call, not ours. The log says so.
#
# WHY IT RE-LAUNCHES ITSELF
#   It deletes the package that owns this script and the unit that started
#   it. So the first run copies the script to /run and starts the copy as its
#   own transient unit, which outlives the purge, then returns at once.
#
#   /run is mounted noexec on the CardputerZero (as on most Debian systems),
#   so the copy is run THROUGH /bin/sh, never as a program. Started directly,
#   systemd refused to exec it, and because a plain service counts as started
#   before the exec, systemd-run still said yes: the button "worked" and
#   nothing was removed. Type=exec makes systemd-run wait for the exec, so a
#   refusal now fails this unit and the panel says so.
set -u

LOG=/var/log/p4wnp1-uninstall.log
UNIT=p4wnp1-uninstall-run

if [ "${1:-}" != "--detached" ]; then
    copy=/run/p4wnp1-uninstall.sh
    echo "== $(date -Is) uninstall requested; handing off to $UNIT ==" >>"$LOG"
    cp -- "$0" "$copy" && chmod 0700 "$copy" || {
        echo "could not copy the uninstaller to $copy" >>"$LOG"; exit 1; }
    # --collect: the transient unit disappears once it has finished.
    if ! systemd-run --quiet --collect --unit="$UNIT" -p Type=exec \
            --description="Remove P4wnP1 from this device" \
            /bin/sh "$copy" --detached >>"$LOG" 2>&1; then
        echo "systemd-run could not start $UNIT; nothing was removed" >>"$LOG"
        rm -f -- "$copy"
        exit 1
    fi
    exit 0
fi

exec >>"$LOG" 2>&1
echo "== $(date -Is) removing P4wnP1 =="

# Auto-start off FIRST, before anything that can fail or take a while. An
# owner who sees the screen stop moving mid-removal power-cycles the device;
# with the gate still enabled it then booted straight back into P4wnP1 (a
# panel that had not been removed yet), instead of to the launcher. Off here,
# any boot from now on opens the launcher, whether the purge below finished,
# failed or was cut short. Both packages' maintainer scripts do this too, but
# only once dpkg reaches them.
if systemctl --global disable p4wnp1_panel-gate.timer >/dev/null 2>&1; then
    echo "auto-start switched off"
fi

# The gadget first: an engine that has crashed leaves one bound, and the host
# would keep seeing a keyboard or a disk until the next reboot.
G=/sys/kernel/config/usb_gadget/mame82_gadget
if [ -e "$G/UDC" ]; then
    echo "" > "$G/UDC" 2>/dev/null && echo "unbound the USB gadget"
fi

export DEBIAN_FRONTEND=noninteractive
pkgs=""
for p in p4wnp1-panel p4wnp1-aloa; do
    # installed, half-installed or only config files left: all get purged.
    st=$(dpkg-query -W -f='${db:Status-Status}' "$p" 2>/dev/null)
    [ -n "$st" ] && [ "$st" != not-installed ] && pkgs="$pkgs $p"
done
if [ -n "$pkgs" ]; then
    # shellcheck disable=SC2086  # a list of fixed package names
    apt-get purge -y $pkgs || dpkg --purge $pkgs
fi

# Now the engine is stopped and cannot rebuild it, take the gadget apart.
# Unbinding alone left the whole configfs tree, the usb0/usb1 interfaces and
# the engine's usbeth bridge (with 172.16.0.1 on it) until the next reboot.
# configfs wants the reverse of the build order: links out of each config
# (and os_desc), then config strings, configs, functions, strings, the gadget.
if [ -d "$G" ]; then
    for l in "$G"/os_desc/* "$G"/configs/*/*; do
        if [ -L "$l" ]; then rm -f -- "$l"; fi
    done
    for d in "$G"/configs/*/strings/* "$G"/configs/* "$G"/functions/* \
             "$G"/strings/*; do
        if [ -d "$d" ]; then rmdir -- "$d" 2>/dev/null; fi
    done
    if rmdir -- "$G" 2>/dev/null; then
        echo "removed the USB gadget"
    else
        echo "could not remove the USB gadget; it goes at the next reboot"
    fi
fi
# The engine's bridge for the USB network (service/SubSysUSB.go). Only if it
# is still a bridge, so an interface of the same name made by someone else is
# left alone.
if [ -d /sys/class/net/usbeth/bridge ]; then
    ip link delete usbeth type bridge 2>/dev/null && echo "removed the usbeth bridge"
fi

# Per-user panel state. Only real login users (uid >= 1000), and only our own
# directory and our own mask link, so nothing else in a home is touched.
#
# Removed AS THE USER, never as root. Everything under a home is the user's to
# rearrange: with ~/.config a symlink to /etc, a root `rm -rf
# ~/.config/p4wnp1_panel` deleted /etc/p4wnp1_panel, and any other directory
# the link pointed at. As the user it can reach only what they could already
# delete. The timeout stops a home on a hung mount from stalling the rest.
getent passwd | while IFS=: read -r user _ uid _ _ home _; do
    [ "$uid" -ge 1000 ] 2>/dev/null || continue
    [ -d "$home" ] || continue
    timeout -k 3 30 runuser -u "$user" -- /bin/sh -c '
        rm -rf -- "$1/.config/p4wnp1_panel"
        mask="$1/.config/systemd/user/p4wnp1_panel-gate.timer"
        if [ -L "$mask" ]; then rm -f -- "$mask"; fi
    ' p4wnp1-uninstall "$home" </dev/null >/dev/null 2>&1 ||
        echo "could not clear the panel state of $user (left as it was)"
done
# The launcher, for each user who owns one and has none running. After an
# auto-start boot the gate had stopped it, and the panel's prerm is what starts
# it again; this covers a prerm that could not (a removal interrupted earlier,
# or a panel package from before that fix). Same rule as the prerm: only a
# user whose APPLaunch is enabled, so no account gets a second launcher, and
# only one with a running user manager (/run/user/<uid>).
for rt in /run/user/*; do
    uid="${rt##*/}"
    [ "$uid" -ge 1000 ] 2>/dev/null || continue
    user="$(getent passwd "$uid" | cut -d: -f1)"
    [ -n "$user" ] || continue
    timeout -k 3 15 runuser -u "$user" -- env XDG_RUNTIME_DIR="$rt" /bin/sh -c '
        systemctl --user is-enabled --quiet APPLaunch.service || exit 0
        systemctl --user is-active --quiet APPLaunch.service && exit 0
        systemctl --user --no-block start APPLaunch.service && echo started
    ' </dev/null 2>/dev/null | grep -q started && echo "reopened the launcher for $user"
done

# Runtime state: the engine's, and the hotspot helper's (share-hotspot.sh
# RUN_DIR). This named /run/p4wnp1-panel, which nothing uses, so the hotspot's
# lease file and log survived until the next reboot.
rm -rf -- /run/p4wnp1 /run/p4wnp1_panel

echo "removed:${pkgs:- nothing was installed}"
echo "left installed: the Debian packages apt pulled in for P4wnP1"
echo "  (hostapd, dnsmasq-base, ...). 'sudo apt autoremove' lists what it would"
echo "  take; it may include things other apps installed, so read it first."
echo "== $(date -Is) done =="
rm -f -- "$0"
