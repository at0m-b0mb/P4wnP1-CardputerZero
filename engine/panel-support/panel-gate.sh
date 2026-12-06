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
# NEVER STRAND THE SCREEN: if the panel is missing or does not start, the
# launcher is started again; no path leaves the owner with no UI. NEVER
# REPLACE A PANEL THE OWNER OPENED: run by hand later, an open panel is left
# alone.
set -u

ENGINE=P4wnP1.service
LAUNCHER=APPLaunch.service
WRAPPER=/usr/lib/p4wnp1_panel/launch

if [ ! -x "$WRAPPER" ] || [ ! -x /usr/bin/p4wnp1_panel ]; then
    echo "panel-gate: the panel is not installed; leaving the launcher"
    exit 0
fi

tries=0
until curl -sf --connect-timeout 1 --max-time 1 http://127.0.0.1:8000/ >/dev/null 2>&1; do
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
if systemctl --user start p4wnp1_panel.service; then
    exit 0
fi
echo "panel-gate: the panel did not start; reopening the launcher"
# --no-block: the launcher is ordered after this unit, so waiting for its
# start from in here would wait for ourselves.
systemctl --user --no-block start "$LAUNCHER" 2>/dev/null || true
exit 0
