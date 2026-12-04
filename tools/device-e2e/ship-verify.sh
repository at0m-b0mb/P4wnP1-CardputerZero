#!/bin/bash
# Install a panel .deb on the device, resync the panel token from the engine's
# live one, then run the tour and bring real framebuffer screenshots home.
# Password once, hidden; the token's bytes are never read or printed.
#   P4E2E_DEVICE=at0m@172.16.0.1 tools/device-e2e/ship-verify.sh app/dist/P4wnP1_X_rev1_arm64.deb
set -uo pipefail
deb="$(cd "$(dirname "${1:?path to the .deb}")" && pwd)/$(basename "$1")"
cd "$(dirname "$0")"
export P4E2E_DEVICE="${P4E2E_DEVICE:-at0m@172.16.0.1}"
if [ -z "${SSHPASS:-}" ]; then
  read -rs -p "Password for $P4E2E_DEVICE (not stored): " SSHPASS; echo
  export SSHPASS
fi
mkdir -p out
log="out/ship-$(date +%H%M%S).log"
{
  echo "== install $(basename "$deb")"
  if ! ./remote.exp push "$deb" /tmp/ | tail -2; then
    echo "copy failed once, retrying"; sleep 2
    ./remote.exp push "$deb" /tmp/ | tail -2 || { echo "copy FAILED twice"; exit 1; }
  fi
  ./remote.exp sudo "dpkg -i /tmp/$(basename "$deb")" | tr -d '\r' | grep -E "Setting up|rror"
  ./remote.exp ssh "dpkg-query -W p4wnp1-panel" | tr -d '\r' | grep p4wnp1

  echo "== resync panel token <- engine token (bytes never read)"
  ./remote.exp sudo "install -D -o at0m -g at0m -m 600 /run/p4wnp1/local.token ~at0m/.config/p4wnp1_panel/token && echo SYNCED" \
    | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host'

  echo "== tour (real framebuffer capture)"
  ./run.sh scenarios/tour.txt
} 2>&1 | tee "$log"
echo "log: tools/device-e2e/$log"
