#!/bin/bash
# Resync the panel's per-user token copy from the engine's live token, then run
# the tour to confirm the panel reaches the service again.
#
# WHY THIS EXISTS
# The panel runs as at0m and reads ~at0m/.config/p4wnp1_panel/token, because it
# cannot read the engine's root-only /run/p4wnp1/local.token. The engine
# regenerates its token at boot and partway through each session, so after a
# reboot the panel's copy is stale, the API answers 401, and the panel shows
# "No service". This copies the live token across so a freshly launched panel
# reads a current one.
#
# The token's CONTENTS are never read or printed here: install(1) copies bytes
# it never shows, and only file metadata (ls -l) is echoed.
#
# This is a stopgap. The durable fix is for the engine to write the per-user
# copy itself whenever it rotates the token.
#
#   P4E2E_DEVICE=at0m@172.16.0.1 tools/device-e2e/synctoken.sh
set -uo pipefail
cd "$(dirname "$0")"
export P4E2E_DEVICE="${P4E2E_DEVICE:-at0m@172.16.0.1}"
if [ -z "${SSHPASS:-}" ]; then
  read -rs -p "Password for $P4E2E_DEVICE (not stored): " SSHPASS; echo
  export SSHPASS
fi

mkdir -p out
log="out/synctoken-$(date +%H%M%S).log"
{
  echo "== service active?"
  ./remote.exp ssh "systemctl is-active P4wnP1.service" | tr -d '\r'

  echo "== token metadata before (no contents are read)"
  ./remote.exp sudo "ls -l /run/p4wnp1/local.token; ls -l ~at0m/.config/p4wnp1_panel/token 2>&1 || true" \
    | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host'

  echo "== sync panel token <- engine token"
  ./remote.exp sudo "install -D -o at0m -g at0m -m 600 /run/p4wnp1/local.token ~at0m/.config/p4wnp1_panel/token && echo SYNCED" \
    | tr -d '\r' | grep -v -E '^sudo-pw:|unable to resolve host'

  echo "== tour after sync"
  ./run.sh scenarios/tour.txt
} 2>&1 | tee "$log"
echo "log: tools/device-e2e/$log"
