#!/bin/sh
# p4wnp1-panel auto-start gate. Run as the user, never root, by
# p4wnp1_panel-gate.service, which starts with the user session BEFORE the
# launcher (APPLaunch) whenever System > Auto-start is on. Installed as
# /usr/lib/p4wnp1-aloa/panel-gate. Whether auto-start is on is not decided
# here: the panel's switch masks p4wnp1_panel-gate.timer, and a masked timer
# never pulls this unit in.
#
# DECIDE BEFORE THE LAUNCHER DRAWS. The launcher's start waits for this unit
# (Before=APPLaunch.service), so the screen still shows the boot logo while
# this runs. Exactly one of the two then opens:
#   - the engine answers: the launcher's queued start is cancelled and the
#     panel opens instead, so the device goes from the boot logo straight to
#     P4wnP1;
#   - the engine is stopped, failed, or silent for about 5 s: this exits and
#     the launcher opens as usual. Nothing opens later. A late start would
#     have to close the launcher and anything the owner opened from it
#     meanwhile, the bug the timer-only gate had.
# At boot the engine has been answering for about 15 s by the time the session
# starts (measured on the device, 2026-12-06), so the first request decides.
#
# THE BOOT LOGO HOLDS THE SCREEN. The CardputerZero image draws it with
# fb_load.service, which keeps the display (DRM master) until it sees APPLaunch
# running. With APPLaunch skipped it never lets go, and the panel draws behind
# the logo forever: found on the device, 2026-12-06. So once the panel has drawn
# its first frame, this stops the splash (the engine's polkit rule allows the
# sudo group exactly that) and the logo gives way to the panel. APPLaunch also
# restores the saved brightness as it starts; this does the same.
#
# NEVER STRAND THE SCREEN: if the panel is missing or does not start, or the
# splash cannot be stopped, the launcher is started instead; no path leaves the
# owner with no UI. NEVER REPLACE A PANEL THE OWNER OPENED: run by hand later,
# an open panel is left alone.
set -u

ENGINE=P4wnP1.service
LAUNCHER=APPLaunch.service
SPLASH=fb_load.service
WRAPPER=/usr/lib/p4wnp1_panel/launch
# Overridable for the package test only, which has no backlight or
# framebuffer. Nothing is gained by setting them: this runs as the user and
# can do nothing the user cannot.
BACKLIGHT=${P4WNP1_GATE_BACKLIGHT:-/sys/class/backlight/backlight}
FB=${P4WNP1_GATE_FB:-/dev/fb0}
# Where the engine answers callers on this device: a unix socket in a
# directory only root can write (the engine's service/api_socket.go).
ENGINE_SOCKET=${P4WNP1_GATE_SOCKET:-/run/p4wnp1-engine/api.sock}

# The saved brightness, or the maximum when none is saved, as APPLaunch's
# restore_startup_backlight() does. Best effort: a screen at the boot default
# is still a screen.
restore_brightness() {
    [ -w "$BACKLIGHT/brightness" ] || return 0
    max=$(cat "$BACKLIGHT/max_brightness" 2>/dev/null)
    case "$max" in '' | *[!0-9]*) return 0 ;; esac
    saved=$(sed -n 's/.*"brightness"[[:space:]]*:[[:space:]]*\([0-9][0-9]*\).*/\1/p' \
        "$HOME/.config/cardputerzero/config.json" 2>/dev/null | head -n 1)
    target=$max
    if [ -n "$saved" ] && [ "$saved" -gt 0 ] && [ "$saved" -lt "$max" ]; then
        target=$saved
    fi
    echo "$target" >"$BACKLIGHT/brightness" 2>/dev/null || true
}

# Wait for the panel's first frame (the framebuffer stops being blank; at most
# 5 s), then stop the splash, so the logo gives way to the panel and not to a
# black screen. 108800 bytes is the whole screen: 320 x 170 at 16 bits. A
# framebuffer that cannot be read counts as drawn. Fails only if the splash
# holds the screen and could not be stopped.
release_splash() {
    [ "$(systemctl show -p SubState --value "$SPLASH" 2>/dev/null)" = running ] || return 0
    n=0
    while cmp -s -n 108800 "$FB" /dev/zero && [ "$n" -lt 50 ]; do
        sleep 0.1
        n=$((n + 1))
    done
    systemctl --no-ask-password stop "$SPLASH"
}

if [ ! -x "$WRAPPER" ] || [ ! -x /usr/bin/p4wnp1_panel ]; then
    echo "panel-gate: the panel is not installed; leaving the launcher"
    exit 0
fi

# Is the engine answering? Asked on its socket, where only the engine can be.
# Any HTTP answer counts: the socket serves the API alone, which says 401 to a
# caller with no token, so there is no -f here. No token is sent and nothing
# is read from the answer; this decides only whether to open the panel, and
# the panel checks the socket for itself before it says anything.
#
# With no socket there, port 8000 is asked as before. That is an engine from
# before the socket, or one that could not make it; either way the panel is
# what tells the owner, so it should open.
engine_answers() {
    if [ -S "$ENGINE_SOCKET" ]; then
        curl -s -o /dev/null --connect-timeout 1 --max-time 1 \
            --unix-socket "$ENGINE_SOCKET" http://localhost/api/v1/rpc 2>/dev/null
        return
    fi
    curl -sf --connect-timeout 1 --max-time 1 http://127.0.0.1:8000/ >/dev/null 2>&1
}

tries=0
until engine_answers; do
    tries=$((tries + 1))
    if [ "$tries" -eq 1 ]; then
        # Waiting holds the launcher, so wait only for an engine that is
        # coming. Unknown (no answer from systemd) still waits: the request
        # above is the real test.
        state=$(systemctl is-active "$ENGINE" 2>/dev/null)
        enabled=$(systemctl is-enabled "$ENGINE" 2>/dev/null)
        case "$state/$enabled" in
            failed/* | */masked | inactive/disabled)
                echo "panel-gate: the engine is ${state:-unknown} (${enabled:-unknown}); leaving the launcher"
                exit 0
                ;;
        esac
    fi
    if [ "$tries" -ge 10 ]; then
        echo "panel-gate: the engine did not answer in 10 tries; leaving the launcher"
        exit 0
    fi
    sleep 0.5
done

if pgrep -x -u "$(id -u)" p4wnp1_panel >/dev/null 2>&1; then
    echo "panel-gate: a panel is already open; leaving it"
    exit 0
fi

# Cancel the launcher's queued start (at login it is waiting for this unit to
# finish) or stop it if it runs. This has to happen HERE: the moment this unit
# exits, a launcher still queued would start and draw. An explicit stop also
# keeps its Restart=always from bringing it back; the panel's wrapper starts it
# again when the panel closes.
systemctl --user stop "$LAUNCHER" 2>/dev/null || true
restore_brightness
if ! systemctl --user start p4wnp1_panel.service; then
    echo "panel-gate: the panel did not start; reopening the launcher"
    # --no-block: the launcher is ordered after this unit, so waiting for its
    # start from in here would wait for ourselves.
    systemctl --user --no-block start "$LAUNCHER" 2>/dev/null || true
    exit 0
fi
if release_splash; then
    exit 0
fi
# The panel is running behind a logo nobody can remove. The launcher makes the
# splash let go by itself, so close the panel and open that instead.
echo "panel-gate: could not stop the boot splash, which would hide the panel; opening the launcher instead"
systemctl --user stop p4wnp1_panel.service 2>/dev/null || true
systemctl --user --no-block start "$LAUNCHER" 2>/dev/null || true
exit 0
