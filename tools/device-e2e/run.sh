#!/bin/bash
# Run one on-device scenario and bring the frames home as PNGs.
#   SSHPASS=... tools/device-e2e/run.sh scenarios/tour.txt
# The password is read from the environment only. P4E2E_DEVICE overrides the
# target (default at0m@<device-ip>; set P4E2E_DEVICE to your device's address).
set -uo pipefail
cd "$(dirname "$0")"
: "${SSHPASS:?set SSHPASS for the device account}"
: "${P4E2E_DEVICE:?set P4E2E_DEVICE to user@device-ip}"
export P4E2E_DEVICE
scenario="${1:?scenario file}"
name="$(basename "$scenario" .txt)"
out="out/$name-$(date +%H%M%S)"
mkdir -p "$out"

# A fresh private directory per run, made by the device account. This was a
# fixed /tmp/p4e2e: removed by root, re-made by the account, then the script in
# it run by root -- so any other local user could create or swap that path in
# between and have root run their python. mktemp -d makes it 0700 and new.
dir="$(./remote.exp ssh "mktemp -d /tmp/p4e2e.XXXXXXXX" | tr -d '\r' \
       | grep -oE '/tmp/p4e2e\.[A-Za-z0-9]{8}' | tail -1)"
[ -n "$dir" ] || { echo "could not make a private directory on the device" >&2; exit 1; }
./remote.exp push inject.py launcher_p4wnp1_selected.raw lock_screen.raw lock_screen_enter.raw "$scenario" "$dir/" >/dev/null
# -I: root's python takes no PYTHON* variables, no user site and no modules
# from the script's directory.
./remote.exp sudo "python3 -I $dir/inject.py $dir/$(basename "$scenario") $dir/out" \
  | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host|^\s*$'
status=${PIPESTATUS[0]}
./remote.exp pull "$dir/out/*" "$out/" >/dev/null
./remote.exp sudo "rm -rf -- $dir" >/dev/null  # root-owned frames
for raw in "$out"/*.raw; do
  [ -e "$raw" ] && python3 -I fb2png.py "$raw" "${raw%.raw}.png" >/dev/null && rm "$raw"
done
echo "frames: $out"
exit "$status"
