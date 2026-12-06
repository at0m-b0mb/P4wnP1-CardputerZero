#!/bin/bash
# Install the panel into a clean Debian arm64 container, check what landed,
# remove it, and check what is left behind. This is the "no SD swapping"
# claim: it has to go on and come off an ordinary system.
set -euo pipefail
cd "$(dirname "$0")"
# The newest version, not the first name in the listing: app/dist keeps every
# release, and `head -1` picked 0.5.0.
DEB=$(ls app/dist/*.deb | sort -V | tail -1)
echo "testing $DEB"

docker run --rm -v "$PWD/app/dist:/pkg:ro" debian:trixie-slim bash -eu -c "
  apt-get update -qq >/dev/null

  echo '--- before ---'
  test -e /usr/bin/p4wnp1_panel && echo '  UNEXPECTED: binary already present' || echo '  clean system'

  echo '--- install ---'
  apt-get install -y -qq /pkg/$(basename "$DEB") >/dev/null 2>&1
  dpkg -s p4wnp1-panel | grep -E '^(Package|Status|Version|Architecture):' | sed 's/^/  /'

  # What this package really ships. It used to check a root unit the panel
  # stopped shipping long ago and only ever PRINTED 'MISSING', so the check
  # could not fail. The auto-start user units (p4wnp1_panel.service and the
  # gate timer under /usr/lib/systemd/user) belong to the ENGINE package:
  # the store refuses root units here, so their absence is asserted instead.
  echo '--- what landed ---'
  missing=0
  for f in /usr/bin/p4wnp1_panel \
           /etc/p4wnp1_panel.conf \
           /usr/lib/p4wnp1_panel/launch \
           /usr/share/APPLaunch/applications/p4wnp1_panel.desktop \
           /usr/share/APPLaunch/share/images/p4wnp1_panel.png; do
    if test -e \"\$f\"; then echo \"  present  \$f\"; else echo \"  MISSING  \$f\"; missing=1; fi
  done
  test \$missing -eq 0 || { echo '  FAIL: the package is missing files it should ship'; exit 1; }
  if dpkg -L p4wnp1-panel | grep -E '^/(usr/)?lib/systemd/(system|user)/'; then
    echo '  FAIL: the panel package ships a systemd unit; those belong to the engine package'
    exit 1
  fi
  echo '  no systemd units in the panel package, as required'

  echo '--- is the binary the right machine? ---'
  head -c 20 /usr/bin/p4wnp1_panel | od -An -tx1 | head -1 | sed 's/^/  ELF header:/'

  echo '--- the launcher entry ---'
  sed 's/^/  /' /usr/share/APPLaunch/applications/p4wnp1_panel.desktop

  echo '--- conffile registered? ---'
  grep p4wnp1 /var/lib/dpkg/info/p4wnp1-panel.conffiles 2>/dev/null | sed 's/^/  /' || echo '  none'

  echo '--- remove ---'
  apt-get remove -y -qq p4wnp1-panel >/dev/null 2>&1
  echo '--- what is left ---'
  left=0
  for f in /usr/bin/p4wnp1_panel \
           /usr/lib/p4wnp1_panel/launch \
           /usr/share/APPLaunch/applications/p4wnp1_panel.desktop \
           /usr/share/APPLaunch/share/images/p4wnp1_panel.png; do
    if test -e \"\$f\"; then echo \"  LEFT BEHIND  \$f\"; left=1; fi
  done
  test \$left -eq 0 || { echo '  FAIL: files left behind after remove'; exit 1; }
  echo '  nothing left behind (conffile is kept by design on remove)'
  test -e /etc/p4wnp1_panel.conf && echo '  /etc/p4wnp1_panel.conf kept -- expected, purge removes it'

  echo '--- purge ---'
  apt-get purge -y -qq p4wnp1-panel >/dev/null 2>&1
  if test -e /etc/p4wnp1_panel.conf; then echo '  FAIL: conffile STILL present after purge'; exit 1; fi
  echo '  conffile removed by purge'
  echo 'INSTALL TEST PASSES'
"
