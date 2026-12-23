#!/bin/bash
# Every host-runnable suite. None of these needs a device.
set -uo pipefail
cd "$(dirname "$0")/app"
OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT
JSON="$OUT/include"; mkdir -p "$JSON/nlohmann"
curl -fsSL --max-time 90 \
  https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp \
  -o "$JSON/nlohmann/json.hpp"

fail=0
run() { printf '\n=== %s ===\n' "$1"; shift; "$@" || fail=1; }

clang++ -std=c++17 -Wall -Wextra tests/test_contrast.cpp -o "$OUT/contrast"
run "theme contrast"  "$OUT/contrast"

clang++ -std=c++17 -Wall -Wextra \
  src/service/redact.cpp tests/test_redact.cpp -o "$OUT/redact"
run "screenshot redaction" "$OUT/redact"

clang++ -std=c++17 -Wall -Wextra tests/test_gadget_budget.cpp -o "$OUT/budget"
run "endpoint budget" "$OUT/budget"

clang++ -std=c++17 -Wall -Wextra \
  src/service/network_custody.cpp tests/test_network_custody.cpp -o "$OUT/custody"
run "network custody" "$OUT/custody"

clang++ -std=c++17 -Wall -Wextra \
  src/service/network_custody.cpp src/service/network_custody_runtime.cpp \
  tests/test_custody_runtime.cpp -o "$OUT/custodyrt"
run "custody against a real machine" "$OUT/custodyrt"

clang++ -std=c++17 -Wall -Wextra -I"$JSON" \
  src/service/status_parse.cpp tests/test_status_parse.cpp -o "$OUT/parse"
run "status parsing"  "$OUT/parse"

clang++ -std=c++17 -Wall -Wextra \
  src/service/freshness.cpp tests/test_freshness.cpp -o "$OUT/freshness"
run "reading freshness" "$OUT/freshness"

clang++ -std=c++17 -Wall -Wextra \
  src/service/backlight.cpp tests/test_backlight.cpp -o "$OUT/backlight"
run "backlight for a shutdown" "$OUT/backlight"

clang++ -std=c++17 -Wall -Wextra \
  src/service/power_prep.cpp tests/test_power_prep.cpp -o "$OUT/powerprep"
run "hotspot down before power-off" "$OUT/powerprep"

clang++ -std=c++17 -Wall -Wextra -I"$JSON" \
  src/service/catalog.cpp tests/test_catalog.cpp -o "$OUT/catalog"
run "stored items and jobs" "$OUT/catalog"

clang++ -std=c++17 -Wall -Wextra \
  src/service/hidscript.cpp tests/test_hidscript.cpp -o "$OUT/hidscript"
run "payload inspector" "$OUT/hidscript"

clang++ -std=c++17 -Wall -Wextra \
  src/service/engine_installer.cpp tests/test_engine_setup.cpp -o "$OUT/enginesetup"
run "engine installer" "$OUT/enginesetup"

clang++ -std=c++17 -Wall -Wextra tests/test_keymap.cpp -o "$OUT/keymap"
run "keyboard map" "$OUT/keymap"

clang++ -std=c++17 -Wall -Wextra src/service/usb_link.cpp tests/test_usb_link.cpp -o "$OUT/usblink"
run "usb link" "$OUT/usblink"

clang++ -std=c++17 -Wall -Wextra tests/test_cable_follow.cpp -o "$OUT/cablefollow"
run "cable page follows the cable" "$OUT/cablefollow"

clang++ -std=c++17 -Wall -Wextra src/service/script_names.cpp tests/test_script_names.cpp -o "$OUT/scriptnames"
run "job script names" "$OUT/scriptnames"

clang++ -std=c++17 -Wall -Wextra \
  src/service/creds_source.cpp tests/test_creds_source.cpp -o "$OUT/creds"
run "first-run creds parsing" "$OUT/creds"

clang++ -std=c++17 -Wall -Wextra \
  src/view/qr_payload.cpp tests/test_qr_payload.cpp -o "$OUT/qr"
run "wifi qr payload" "$OUT/qr"

clang++ -std=c++17 -Wall -Wextra \
  src/service/child_proc.cpp tests/test_child_proc.cpp -o "$OUT/childproc"
run "installer child process" "$OUT/childproc"

clang++ -std=c++17 -Wall -Wextra \
  src/app/application_config.cpp tests/test_application_config.cpp -o "$OUT/appcfg"
run "application config" "$OUT/appcfg"

# Built twice: once as the simulator and these suites are, and once as the
# device is, with the test overrides compiled out. The second run checks that
# the environment cannot then say where the engine is.
clang++ -std=c++17 -Wall -Wextra \
  src/service/socket_trust.cpp src/service/engine_endpoint.cpp \
  tests/test_socket_trust.cpp -o "$OUT/socktrust"
run "which socket is the engine's" "$OUT/socktrust"
clang++ -std=c++17 -Wall -Wextra -DP4WNP1_DEV_OVERRIDES=0 \
  src/service/socket_trust.cpp src/service/engine_endpoint.cpp \
  tests/test_socket_trust.cpp -o "$OUT/socktrust-device"
run "the engine's place, built as the device is" "$OUT/socktrust-device" device

# The remote panel's socket and pump(), with a stand-in for the screen.
clang++ -std=c++17 -Wall -Wextra -Isrc/platform -Isrc/service \
  src/platform/screen_mirror.cpp tests/test_mirror_queue.cpp -o "$OUT/mirrorq"
run "remote panel key queue" "$OUT/mirrorq"

clang++ -std=c++17 -Wall -Wextra -I"$JSON" \
  src/service/status_parse.cpp src/service/catalog.cpp src/service/rpc_client.cpp src/service/script_names.cpp \
  src/service/socket_trust.cpp src/service/engine_endpoint.cpp \
  tests/test_rpc_integration.cpp \
  -lcurl -o "$OUT/rpc"
printf 'test-token-not-a-real-credential' > "$OUT/good.token"
printf 'wrong-token' > "$OUT/bad.token"
# Something already answering on 8099 would be tested in the fake's place --
# a stale fake from an earlier run, or anything else -- and pass or fail for
# reasons that have nothing to do with this tree. Refuse instead.
if curl -s -o /dev/null --max-time 2 http://127.0.0.1:8099/; then
  printf '\n=== rpc against the fake service ===\nport 8099 is already in use; stop whatever holds it and re-run\n'
  fail=1
else
  python3 tests/fake_service.py 8099 >/dev/null 2>&1 & FAKE=$!
  # Up to 10 s for it to listen. The loop had no sleep, so on a slow start it
  # spent its 40 tries in a few milliseconds and the suite ran against nothing.
  ready=0
  for _ in $(seq 1 100); do
    if curl -s -o /dev/null --max-time 1 http://127.0.0.1:8099/api/v1/rpc; then ready=1; break; fi
    sleep 0.1
  done
  if [ $ready -eq 1 ]; then
    run "rpc against the fake service" "$OUT/rpc" http://127.0.0.1:8099 "$OUT/good.token" "$OUT/bad.token"

    # The same suite again over a unix socket, as the engine's own socket is
    # reached, plus the cases only that transport has: who is on the other
    # end. The fake on 8099 stays up for those. It plays whatever holds the
    # engine's port, and counts what it is sent.
    #
    # A socket path has about a hundred bytes to live in, and macOS puts
    # mktemp's folders deep; /tmp is short on both systems.
    SOCKDIR=$(mktemp -d /tmp/p4rpc.XXXXXX); mkdir "$SOCKDIR/engine"; chmod 755 "$SOCKDIR/engine"
    SOCK=$SOCKDIR/engine/api.sock
    python3 tests/fake_service.py --unix "$SOCK" >/dev/null 2>&1 & UFAKE=$!
    uready=0
    for _ in $(seq 1 100); do
      if curl -s -o /dev/null --max-time 1 --unix-socket "$SOCK" http://localhost/api/v1/rpc; then uready=1; break; fi
      sleep 0.1
    done
    if [ $uready -eq 1 ]; then
      run "rpc against the fake service, over a unix socket" \
        "$OUT/rpc" "unix:$SOCK" "$OUT/good.token" "$OUT/bad.token" http://127.0.0.1:8099
    else
      printf '\n=== rpc against the fake service, over a unix socket ===\nthe fake service never started listening on %s\n' "$SOCK"
      fail=1
    fi
    kill $UFAKE 2>/dev/null; wait $UFAKE 2>/dev/null
    rm -rf "$SOCKDIR"
  else
    printf '\n=== rpc against the fake service ===\nthe fake service never started listening on 8099\n'
    fail=1
  fi
  kill $FAKE 2>/dev/null; wait $FAKE 2>/dev/null
fi

printf '\n%s\n' "$([ $fail -eq 0 ] && echo 'ALL SUITES PASS' || echo 'SUITE FAILURES')"
exit $fail
