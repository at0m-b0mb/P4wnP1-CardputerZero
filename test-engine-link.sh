#!/usr/bin/env bash
#
# test-engine-link.sh -- who the panel will talk to, with real accounts.
#
#   ./test-engine-link.sh
#
# The panel tells the engine from something that only answers like it by who
# owns a socket and who is listening on it. On one account (the Mac, where
# run-tests.sh runs) most of that cannot be arranged: everything belongs to
# the same user. This runs the same code in a throwaway Debian container,
# where there is a root to be the engine, an ordinary user to be the panel and
# another to be the program that should not be believed.
#
# WHAT IT COVERS
#   1. the socket-trust and RPC suites as root (their second-account cases
#      run here and nowhere else) and as an ordinary user
#   2. the panel's own rule, built as the device builds it (test overrides
#      compiled out), at the device's real paths:
#        /run/p4wnp1-engine/api.sock          the engine's socket
#        /usr/lib/p4wnp1-aloa/api-socket      "this engine has a socket"
#        127.0.0.1:8000                       where an old engine is reached
#      against a root engine, a dead one, and seven ways of putting something
#      else in its place. Each stand-in counts the requests it is sent.
#   3. controls: the same probe with a check taken out believes the stand-in,
#      so each refusal above is that check working and not an accident.
#
# WHAT IT CANNOT COVER
#   The real engine, systemd, a boot, or the launcher starting the panel. The
#   engine here is tests/fake_service.py. Those are checks for the device.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
[ -f "$HERE/app/tests/engine_link_probe.cpp" ] || { echo "run from the repository" >&2; exit 2; }

docker run --pull=never --rm -i --platform linux/arm64 \
    -v "$HERE/app/src:/src/app/src:ro" -v "$HERE/app/tests:/src/app/tests:ro" \
    debian:trixie-slim bash -s <<'SCRIPT'
set -uo pipefail
PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); printf '  \033[1;32mPASS\033[0m  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  \033[1;31mFAIL\033[0m  %s\n' "$1"; [ -n "${2:-}" ] && printf '        %s\n' "$2"; }

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null 2>&1
apt-get install -y -qq --no-install-recommends g++ libcurl4-openssl-dev nlohmann-json3-dev \
    python3 curl ca-certificates procps >/dev/null 2>&1 || { echo "could not install the build tools" >&2; exit 2; }
command -v pkill >/dev/null || { echo "no pkill: the stand-ins could not be stopped" >&2; exit 2; }

# Our own copy: the mount is read-only, and the controls edit the source.
mkdir -p /work && cp -R /src/app /work/app && cd /work/app || exit 2
useradd -m -u 1000 panel      # the account the launcher runs the panel as
useradd -m -u 1001 other      # another program on the device
as() { local who=$1; shift; runuser -u "$who" -- "$@"; }

SVC="src/service/status_parse.cpp src/service/catalog.cpp src/service/rpc_client.cpp src/service/script_names.cpp \
     src/service/socket_trust.cpp src/service/engine_endpoint.cpp"
TRUST="src/service/socket_trust.cpp src/service/engine_endpoint.cpp"
B=/opt/p4test; mkdir -p $B
build() { # $1 output, rest: flags and sources
    local out=$1; shift
    # shellcheck disable=SC2086
    g++ -std=c++17 -Wall -Wextra -Werror "$@" -o "$out" 2> "$out.log" || { echo "BUILD FAILED: $out"; head -20 "$out.log"; exit 2; }
}
# shellcheck disable=SC2086
{
build $B/socktrust        $TRUST tests/test_socket_trust.cpp
build $B/socktrust-device -DP4WNP1_DEV_OVERRIDES=0 $TRUST tests/test_socket_trust.cpp
build $B/rpc              $SVC tests/test_rpc_integration.cpp -lcurl
build $B/probe            -DP4WNP1_DEV_OVERRIDES=0 $SVC tests/engine_link_probe.cpp -lcurl
}
echo "built with $(g++ --version | head -1), libcurl $(curl-config --version 2>/dev/null || curl --version | head -1 | cut -d' ' -f2)"

printf 'test-token-not-a-real-credential' > /opt/p4test/good.token
printf 'wrong-token' > /opt/p4test/bad.token
chmod 644 /opt/p4test/*.token

wait_tcp()  { for _ in $(seq 1 80); do curl -s -o /dev/null --max-time 1 "http://127.0.0.1:$1/api/v1/rpc" && return 0; sleep 0.1; done; return 1; }
wait_unix() { for _ in $(seq 1 80); do curl -s -o /dev/null --max-time 1 --unix-socket "$1" http://localhost/api/v1/rpc && return 0; sleep 0.1; done; return 1; }
suite() { # $1 name, rest: command. Passes when the command exits 0.
    local name=$1; shift
    if "$@" > /tmp/suite.out 2>&1; then
        ok "$name ($(grep -c ' pass$' /tmp/suite.out) checks, $(grep -c ' skip$' /tmp/suite.out) skipped)"
    else
        bad "$name" "$(grep -E 'FAIL$' /tmp/suite.out | head -3 | tr '\n' ';')"
    fi
}

printf '\n=== 1. the suites, with a second account to hand ===\n'
suite "socket trust, as root: the second-account cases run" $B/socktrust
grep -q "another account" /tmp/suite.out || bad "the second-account cases did not run as root"
suite "socket trust, as an ordinary user" as panel $B/socktrust
suite "socket trust, built as the device is" as panel env P4WNP1_API=http://elsewhere.invalid:8000 $B/socktrust-device device

rpc_suites() { # $1 = the account to run as
    local who=$1 d
    rm -f /tmp/.acted.json /tmp/.acted2.json   # the suite writes these; the last account's are not ours to overwrite
    d=$(as "$who" mktemp -d /tmp/p4rpc.XXXXXX); chmod 755 "$d"
    as "$who" mkdir "$d/engine"; chmod 755 "$d/engine"
    as "$who" python3 tests/fake_service.py 8099 > /dev/null 2>&1 & local a=$!
    as "$who" python3 tests/fake_service.py --unix "$d/engine/api.sock" > /dev/null 2>&1 & local b=$!
    if wait_tcp 8099 && wait_unix "$d/engine/api.sock"; then
        suite "rpc over a TCP port, as $who" as "$who" $B/rpc http://127.0.0.1:8099 $B/good.token $B/bad.token
        suite "rpc over the unix socket, as $who" as "$who" $B/rpc "unix:$d/engine/api.sock" $B/good.token $B/bad.token http://127.0.0.1:8099
        if [ "$who" = root ]; then
            if grep -q "that listener was sent not one byte *pass" /tmp/suite.out; then
                ok "...including another account listening behind root's files"
            else
                bad "the case that needs root did not run or did not pass"
            fi
        fi
    else
        bad "the fakes did not start for $who"
    fi
    pkill -f "fake_service.py" 2>/dev/null; wait $a $b 2>/dev/null
    rm -rf "$d"
}
# The RPC suite writes beside its token files.
chmod 777 $B
rpc_suites root
rpc_suites panel

printf '\n=== 2. the panel'"'"'s rule at the device'"'"'s real paths, as the device builds it ===\n'
DIR=/run/p4wnp1-engine; SOCK=$DIR/api.sock; MARKER=/usr/lib/p4wnp1-aloa/api-socket
mkdir -p /usr/lib/p4wnp1-aloa
PIDS=""
fake_unix() { # $1 who, $2 path: a stand-in listening there, connectable by anyone
    as "$1" python3 tests/fake_service.py --unix "$2" > /dev/null 2>&1 & PIDS="$PIDS $!"
    wait_unix "$2" || echo "    (the stand-in at $2 did not start)"
    chmod 666 "$2"
}
fake_tcp() { # $1 who: a stand-in on port 8000
    as "$1" python3 tests/fake_service.py 8000 > /dev/null 2>&1 & PIDS="$PIDS $!"
    wait_tcp 8000 || echo "    (the stand-in on port 8000 did not start)"
}
stop_all() { pkill -f fake_service.py 2>/dev/null; for p in $PIDS; do wait "$p" 2>/dev/null; done; PIDS=""; rm -rf $DIR /home/other/e; }
posts_unix() { curl -s --max-time 2 --unix-socket "$1" http://localhost/__posts | python3 -c "import json,sys; print(json.load(sys.stdin)['posts'])" 2>/dev/null || echo "?"; }
posts_tcp()  { curl -s --max-time 2 http://127.0.0.1:8000/__posts | python3 -c "import json,sys; print(json.load(sys.stdin)['posts'])" 2>/dev/null || echo "?"; }
probe() { as panel "${PROBE:-$B/probe}" $B/good.token; }
# $1 what, $2 the probe's line, $3 a pattern it must match
expect() { if printf '%s' "$2" | grep -Eq "$3"; then ok "$1"; else bad "$1" "$2"; fi; }
# $1 what, $2 a count, $3 the count it must be
count() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "sent $2, expected $3"; fi; }

# --- the engine as it is: root's folder, root's socket, root listening -----
: > $MARKER
mkdir $DIR; chmod 755 $DIR
fake_unix root $SOCK
line=$(probe)
expect "a root engine on its socket is reached by an ordinary user" "$line" '^link=socket ok=1 status=200 label=\[engine socket\]'
count  "...and was sent that one call" "$(posts_unix $SOCK)" 1
line=$(as panel env P4WNP1_API=http://127.0.0.1:8000 P4WNP1_ENGINE_UID=1001 P4WNP1_ENGINE_MARKER=/nonexistent $B/probe $B/good.token)
expect "the panel's environment cannot move it (overrides are compiled out)" "$line" '^link=socket ok=1 '
stop_all

# --- the engine is down, and something else holds its old port -------------
fake_tcp other
line=$(probe)
expect "engine down: the panel talks to nothing and says so" "$line" '^link=refused ok=0 status=0 .*error=\[the engine is not running\]'
count  "...and whatever holds port 8000 was sent nothing" "$(posts_tcp)" 0

# A socket file left behind by an engine that was killed: nobody listening.
mkdir $DIR; chmod 755 $DIR
python3 -c "import socket,sys; s=socket.socket(socket.AF_UNIX); s.bind(sys.argv[1])" $SOCK; chmod 666 $SOCK
line=$(probe)
expect "a socket nobody listens on: not listening, and no fallback" "$line" '^link=socket ok=0 status=0 .*error=\[the engine is not listening\]'
count  "...port 8000 still sent nothing" "$(posts_tcp)" 0
rm -rf $DIR

# --- something else, where the engine should be ----------------------------
# Each time: `other` listens, the panel must refuse, and `other` must have
# been sent nothing -- on the socket or on port 8000.
theirs() { as other mkdir -p /home/other/e; chmod 755 /home/other /home/other/e; fake_unix other /home/other/e/api.sock; }

mkdir $DIR; chown other:other $DIR; chmod 755 $DIR
fake_unix other $SOCK
line=$(probe)
expect "the folder belongs to another account: refused" "$line" "^link=refused ok=0 .*error=\[the engine socket's folder is not the engine's\]"
count  "...its listener was sent nothing" "$(posts_unix $SOCK)" 0
pkill -u other -f -- "--unix" 2>/dev/null; rm -rf $DIR

mkdir $DIR; chmod 777 $DIR
fake_unix other $SOCK
line=$(probe)
expect "root's folder, but anyone may write it: refused" "$line" "^link=refused ok=0 .*error=\[others can write the engine socket's folder\]"
count  "...its listener was sent nothing" "$(posts_unix $SOCK)" 0
pkill -u other -f -- "--unix" 2>/dev/null; rm -rf $DIR

theirs
mkdir $DIR; chmod 755 $DIR; mv /home/other/e/api.sock $SOCK
line=$(probe)
expect "root's folder, another account's socket in it: refused" "$line" "^link=refused ok=0 .*error=\[the engine socket is not the engine's\]"
count  "...its listener was sent nothing" "$(posts_unix $SOCK)" 0
pkill -u other -f -- "--unix" 2>/dev/null; rm -rf $DIR

theirs
ln -s /home/other/e $DIR
line=$(probe)
expect "the folder is a link to another account's: refused" "$line" '^link=refused ok=0 '
count  "...its listener was sent nothing" "$(posts_unix /home/other/e/api.sock)" 0
pkill -u other -f -- "--unix" 2>/dev/null; rm -f $DIR; rm -rf /home/other/e

# Every file root's, the listener not: only the kernel can tell.
theirs
mkdir $DIR; chmod 755 $DIR; mv /home/other/e/api.sock $SOCK; chown root:root $SOCK
line=$(probe)
expect "root's files, another account listening: refused by who answers" "$line" '^link=socket ok=0 status=0 .*error=\[the engine socket was answered by another account\]'
count  "...that listener was sent nothing" "$(posts_unix $SOCK)" 0
count  "through all of it, port 8000 was sent nothing" "$(posts_tcp)" 0

printf '\n=== 3. controls: take a check out and the stand-in is believed ===\n'
# Still standing: root's files with `other` listening behind them.
mkdir -p /work/ctl-peer && cp -R /work/app /work/ctl-peer/app
python3 - /work/ctl-peer/app/src/service/socket_trust.cpp <<'PY' || { echo "control patch did not apply"; exit 2; }
import sys
p = sys.argv[1]; s = open(p).read()
old = "    if (peer != owner) {"
assert s.count(old) == 1
open(p, "w").write(s.replace(old, "    if (false && peer != owner) {"))
PY
( cd /work/ctl-peer/app && g++ -std=c++17 -w -DP4WNP1_DEV_OVERRIDES=0 $SVC tests/engine_link_probe.cpp -lcurl -o $B/probe-nopeer ) || exit 2
line=$(PROBE=$B/probe-nopeer probe)
expect "without the who-is-listening check, that listener is believed" "$line" '^link=socket ok=1 status=200'
count  "...and is sent the call, token and all" "$(posts_unix $SOCK)" 1
stop_all

mkdir -p /work/ctl-path && cp -R /work/app /work/ctl-path/app
python3 - /work/ctl-path/app/src/service/socket_trust.cpp <<'PY' || { echo "control patch did not apply"; exit 2; }
import sys
p = sys.argv[1]; s = open(p).read()
for old in ("    if (peer != owner) {", "    if (d.st_uid != owner) {", "    if (sock.st_uid != owner) {"):
    assert s.count(old) == 1
    s = s.replace(old, "    if (false) {")
open(p, "w").write(s)
PY
( cd /work/ctl-path/app && g++ -std=c++17 -w -DP4WNP1_DEV_OVERRIDES=0 $SVC tests/engine_link_probe.cpp -lcurl -o $B/probe-noowner ) || exit 2
mkdir $DIR; chown other:other $DIR; chmod 755 $DIR
fake_unix other $SOCK
line=$(probe)
expect "(the real probe refuses another account's folder and socket)" "$line" '^link=refused ok=0 '
line=$(PROBE=$B/probe-noowner probe)
expect "without the ownership checks, they are believed" "$line" '^link=socket ok=1 status=200'
count  "...and sent the call" "$(posts_unix $SOCK)" 1
stop_all

printf '\n=== 4. an engine from before the socket ===\n'
rm -f $MARKER
fake_tcp root
line=$(probe)
expect "no marker: an old engine is reached on port 8000" "$line" '^link=legacy ok=1 status=200 label=\[127\.0\.0\.1:8000, not verified\]'
count  "...and was sent that one call" "$(posts_tcp)" 1
stop_all

printf '\n%d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
SCRIPT
