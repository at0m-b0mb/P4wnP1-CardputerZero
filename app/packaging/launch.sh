#!/bin/sh
# p4wnp1_panel launcher: manages display exclusivity on the CardputerZero.
#
# The CardputerZero's screen is a single framebuffer (/dev/fb0) shared by the
# APPLaunch launcher and any app it starts. Two LVGL applications drawing to
# the same framebuffer at the same time produces visual corruption, so this
# wrapper:
#   1. Stops the APPLaunch service to yield /dev/fb0.
#   2. Clears the framebuffer so no stale pixels bleed through, if APPLaunch
#      was on screen. At boot it never is: the auto-start gate cancels its
#      start before it draws, and the boot logo stays up until the panel's
#      first frame.
#   3. Runs the panel binary.
#   4. Restarts APPLaunch when the panel exits, so the user gets their launcher
#      back.
#
# APPLaunch runs as a systemd user service with Restart=always. A plain pkill
# just makes systemd restart it; the right lever is `systemctl --user stop`.
set -u

PANEL=/usr/bin/p4wnp1_panel
APPLAUNCH_UNIT=APPLaunch.service

# Started FROM APPLaunch (its menu), we are a child in APPLaunch's own cgroup:
# stopping the unit would kill us with it, and APPLaunch already pauses itself
# and hands over the screen for an external app. Only the auto-start path (the
# p4wnp1_panel user unit, its own cgroup) has to stop the launcher and bring it
# back. This went unnoticed while the panel ran as root, where `systemctl
# --user` reaches no session and both calls were silent no-ops.
if grep -q "/${APPLAUNCH_UNIT}\$" /proc/$$/cgroup 2>/dev/null; then
    "$PANEL" "$@"
    exit $?
fi

stop_applaunch() {
    # Stop the systemd-managed APPLaunch service, which is the only clean way
    # to keep it down (it has Restart=always).
    systemctl --user stop "$APPLAUNCH_UNIT" 2>/dev/null || true
    sleep 0.3
}

clear_framebuffer() {
    dd if=/dev/zero of=/dev/fb0 bs=4096 count=32 2>/dev/null || true
}

restart_applaunch() {
    clear_framebuffer
    systemctl --user start "$APPLAUNCH_UNIT" 2>/dev/null || true
}

case "$(systemctl --user is-active "$APPLAUNCH_UNIT" 2>/dev/null)" in
    inactive | failed)
        # Nothing of the launcher is on screen. At boot the auto-start gate
        # cancelled its start before it drew, so the screen still shows the
        # boot logo: leave it until the panel's first frame replaces it, not
        # black for the second and a half the panel takes to start. The stop
        # still cancels a start that may be queued.
        systemctl --user stop "$APPLAUNCH_UNIT" 2>/dev/null || true
        ;;
    *)
        stop_applaunch
        clear_framebuffer
        ;;
esac
"$PANEL" "$@"
rc=$?
restart_applaunch
exit $rc
