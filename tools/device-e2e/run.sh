#!/bin/bash
# Run one on-device scenario and bring the frames home as PNGs.
#   SSHPASS=... tools/device-e2e/run.sh scenarios/tour.txt
# The password is read from the environment only. P4E2E_DEVICE overrides the
# target (default at0m@10.0.0.100).
set -uo pipefail
cd "$(dirname "$0")"
: "${SSHPASS:?set SSHPASS for the device account}"
export P4E2E_DEVICE="${P4E2E_DEVICE:-at0m@10.0.0.100}"
scenario="${1:?scenario file}"
name="$(basename "$scenario" .txt)"
out="out/$name-$(date +%H%M%S)"
mkdir -p "$out"

./remote.exp sudo "rm -rf /tmp/p4e2e" >/dev/null  # root-owned frames from the last run
./remote.exp ssh "mkdir -p /tmp/p4e2e" >/dev/null
./remote.exp push inject.py launcher_p4wnp1_selected.raw lock_screen.raw lock_screen_enter.raw "$scenario" /tmp/p4e2e/ >/dev/null
./remote.exp sudo "python3 /tmp/p4e2e/inject.py /tmp/p4e2e/$(basename "$scenario") /tmp/p4e2e/out" \
  | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host|^\s*$'
status=${PIPESTATUS[0]}
./remote.exp pull "/tmp/p4e2e/out/*" "$out/" >/dev/null
for raw in "$out"/*.raw; do
  [ -e "$raw" ] && python3 -I fb2png.py "$raw" "${raw%.raw}.png" >/dev/null && rm "$raw"
done
echo "frames: $out"
exit "$status"
