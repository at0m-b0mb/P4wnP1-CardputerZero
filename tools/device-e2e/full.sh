#!/bin/bash
# Install a panel .deb on the device, then run the USB report and every
# scenario. Asks for the device password once, hidden, and keeps it in this
# process only: never in argv, on disk or in the log.
#   tools/device-e2e/full.sh app/dist/P4wnP1_X_rev1_arm64.deb
set -uo pipefail
deb="$(cd "$(dirname "${1:?path to the .deb}")" && pwd)/$(basename "$1")"
cd "$(dirname "$0")"
export P4E2E_DEVICE="${P4E2E_DEVICE:?set P4E2E_DEVICE=user@device}"
if [ -z "${SSHPASS:-}" ]; then
  read -rs -p "Password for $P4E2E_DEVICE (not stored): " SSHPASS; echo
  export SSHPASS
fi
mkdir -p out
log="out/full-$(date +%H%M%S).log"
{
  echo "== install $(basename "$deb")"
  # One retry: a first connection right after the prompt has dropped once.
  if ! ./remote.exp push "$deb" /tmp/ | tail -3; then
    echo "copy failed once, retrying"
    sleep 2
    ./remote.exp push "$deb" /tmp/ | tail -3 || { echo "copy FAILED twice: not installing"; exit 1; }
  fi
  ./remote.exp sudo "dpkg -i /tmp/$(basename "$deb")" | tr -d '\r' | grep -E "Setting up|rror"
  ./remote.exp ssh "dpkg-query -W p4wnp1-panel" | tr -d '\r' | grep p4wnp1
  echo "== usb report"
  ./remote.exp push ../usb-diag.sh /tmp/ >/dev/null
  ./remote.exp sudo "bash /tmp/usb-diag.sh" | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host'
  echo "== tour";        ./run.sh scenarios/tour.txt
  echo "== run_payload"; ./run.sh scenarios/run_payload.txt
} 2>&1 | tee "$log"
echo "log: tools/device-e2e/$log"
