#!/bin/bash
# Hostile-input tests: the whole panel, built with AddressSanitizer and UBSan,
# against an engine, a mirror client and an install helper that all misbehave.
# Nothing here needs a device, and nothing leaves this machine: the stand-ins
# listen on 127.0.0.1 and a unix socket in a temporary folder.
#
#   ./test-hostile.sh            a quick pass (about three minutes after the first build)
#   TRIALS=60 ./test-hostile.sh  more engine trials per mode (the audit ran 240/80/60/60)
#   FUZZ=1500000 ./test-hostile.sh
#
# WHAT IT COVERS
#   1. every parser of text the panel did not write, fuzzed in-process
#   2. the panel walking its pages with random keys while the engine's port
#      answers with hostile contents, wrong types and broken transport; the
#      same again with that engine behind the unix socket; and something that
#      is not the engine answering on the socket and on port 8000, which the
#      panel must walk past without sending it anything
#   3. the mirror socket: malformed commands, floods, stalled and vanishing clients
#   4. the mirror refusing frames and keys while the one-time password is up
#   5. the engine installer card against a helper that floods, stalls and lies
#
# WHAT A PASS MEANS, AND DOES NOT
#   No memory error, no undefined behaviour in our own code, no crash and no
#   hang (every run has a deadline) across the inputs tried. It is a test, not
#   a proof: it says nothing about inputs it did not try, about the device's
#   own kernel and drivers, or about the root-side scripts, which
#   test-uninstall-autoboot.sh and shellcheck cover.
#
# NOTES
#   - Uses the simulator build (the darwin-arm64 preset) in its own folder,
#     app/build/darwin-arm64-asan. The first run compiles LVGL: a few minutes.
#   - The simulator saves its settings to app/config/p4wnp1_panel.conf; that
#     file is put back at the end.
#   - Sanitizer reports inside LVGL itself (a signed shift in its NEON blend
#     code) are counted separately and do not fail the run.
#   - Stack traces are not symbolized: on macOS the symbolizer needs Developer
#     Tools access and waits forever for it when it is not granted, which
#     looks exactly like the panel hanging.
set -uo pipefail
cd "$(dirname "$0")/app" || exit 1
APP=$PWD
H=$APP/tests/hostile
TRIALS=${TRIALS:-12}
FUZZ=${FUZZ:-200000}
JOBS=${JOBS:-4}
OUT=$(mktemp -d)
BIN=$APP/build/darwin-arm64-asan/Debug/p4wnp1_panel
JSON=$APP/.cache/darwin-arm64-deps/nlohmann_json-src/include
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer -g"
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:exitcode=99:symbolize=0
export UBSAN_OPTIONS=print_stacktrace=0:halt_on_error=0:symbolize=0
fail=0
cp config/p4wnp1_panel.conf "$OUT/conf.keep"
cleanup() {
    cp "$OUT/conf.keep" "$APP/config/p4wnp1_panel.conf"
    [ -f "$OUT/pids" ] && xargs kill < "$OUT/pids" 2>/dev/null
    [ "$fail" -eq 0 ] && rm -rf "$OUT" || echo "logs kept in $OUT"
}
trap cleanup EXIT
section() { printf '\n=== %s ===\n' "$1"; }
# A report in our own code, as opposed to one inside a dependency.
ours() { grep -E "runtime error:" "$1" | grep -vc "darwin-arm64-deps"; }
bad_log() { grep -qE "AddressSanitizer|terminate called|libc\+\+abi" "$1" || [ "$(ours "$1")" -gt 0 ]; }
deadline() { local s=$1; shift; perl -e 'alarm shift; exec @ARGV' "$s" "$@"; }

section "build the panel with AddressSanitizer and UBSan"
if [ ! -f build/darwin-arm64-asan/build.ninja ]; then
    cmake --preset darwin-arm64 -B build/darwin-arm64-asan \
        -DCMAKE_C_FLAGS="$SAN" -DCMAKE_CXX_FLAGS="$SAN" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" > "$OUT/configure.log" 2>&1 ||
        { tail -20 "$OUT/configure.log"; exit 1; }
fi
cmake --build build/darwin-arm64-asan --config Debug > "$OUT/build.log" 2>&1 ||
    { grep -E "error|FAILED" -A5 "$OUT/build.log" | head -40; exit 1; }
echo "built: ${BIN#$APP/}"

section "1. parsers, fuzzed in-process ($FUZZ inputs x 2 seeds)"
# shellcheck disable=SC2086
clang++ -std=c++17 -O1 $SAN -fno-sanitize-recover=undefined -I"$JSON" -Isrc/service -Isrc/view \
    src/service/status_parse.cpp src/service/catalog.cpp src/service/script_names.cpp \
    src/service/redact.cpp src/service/engine_installer.cpp src/service/creds_source.cpp \
    src/view/qr_payload.cpp tests/hostile/fuzz_parsers.cpp -o "$OUT/fuzz" || exit 1
for seed in 1 2; do
    if deadline 900 "$OUT/fuzz" "$FUZZ" "$seed" > "$OUT/fuzz-$seed.log" 2>&1; then
        tail -1 "$OUT/fuzz-$seed.log"
    else
        echo "FAIL seed $seed"; head -20 "$OUT/fuzz-$seed.log"; fail=1
    fi
done

# One panel run against the hostile engine: page and keys follow from the seed.
cat > "$OUT/trial.sh" <<'TRIAL'
#!/bin/bash
seed=$1; mode=$2; nkeys=$3; via=${4:-tcp}
port=$((8200 + seed % 300)); home=$OUT/home-$seed; log=$OUT/trial-$seed.log
mkdir -p "$home"; printf 'not-a-real-token' > "$home/token"
if [ "$via" = unix ]; then
  # The engine's own socket, as the panel reaches a real one: a folder of its
  # own, short enough for a socket path. The stand-in runs as this account, so
  # this account is who the panel is told to expect.
  sd=$(mktemp -d /tmp/p4h.XXXXXX); mkdir "$sd/engine"; chmod 755 "$sd/engine"
  listen=unix:$sd/engine/api.sock; api=$listen
  stats() { curl -s --max-time 2 --unix-socket "$sd/engine/api.sock" http://localhost/__stats; }
else
  sd=; listen=$port; api=http://127.0.0.1:$port
  stats() { curl -s --max-time 2 http://127.0.0.1:$port/__stats; }
fi
python3 "$H/chaos_service.py" $listen $seed $mode > "$OUT/svc-$seed.log" 2>&1 & svc=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "chaos ready" "$OUT/svc-$seed.log" 2>/dev/null && break; sleep 0.2; done
keys=$(python3 - $seed $nkeys <<'PY'
import random, sys
r = random.Random(int(sys.argv[1]) * 7919 + 1)
pool = ["tab"] * 6 + ["down"] * 6 + ["up"] * 3 + ["enter"] * 5 + ["y"] * 2 + ["esc"] * 2 + \
       ["left", "right", "space", "del", "help", "q", "n", "s", "l", "d", "e", "b", "4", "5", "6", "7", "8"]
print(",".join(r.choice(pool) for _ in range(int(sys.argv[2]))))
PY
)
pages=(status cable payloads loadouts jobs system network bluetooth); page=${pages[$((seed % 8))]}
( cd "$APP" && HOME=$home SDL_VIDEODRIVER=dummy P4WNP1_API=$api P4WNP1_ENGINE_UID=$(id -u) P4WNP1_TOKEN=$home/token \
  P4WNP1_PAGE=$page P4WNP1_KEYS="$keys" P4WNP1_SHOT=1200 P4WNP1_MIRROR_SOCKET=$OUT/m-$seed.sock \
  perl -e 'alarm 120; exec @ARGV' "$BIN" > "$log" 2>&1 )
rc=$?
calls=$(stats | python3 -c "import json,sys; print(sum(json.load(sys.stdin).values()))" 2>/dev/null)
kill $svc 2>/dev/null; wait $svc 2>/dev/null
[ -n "$sd" ] && rm -rf "$sd"
ours=$(grep -E "runtime error:" "$log" | grep -vc "darwin-arm64-deps")
verdict=ok
if grep -qE "AddressSanitizer|terminate called|libc\+\+abi" "$log" || [ "$ours" -gt 0 ]; then verdict=FINDING
elif [ $rc -eq 142 ]; then verdict=HANG
elif [ $rc -ne 0 ]; then verdict=EXIT-$rc
elif [ "${calls:-0}" -lt 1 ]; then verdict=NEVER-ASKED; fi   # a run that never reached the engine proves nothing
echo "$seed $mode $page $verdict calls=${calls:-0} via=$via"
if [ "$verdict" = ok ]; then rm -rf "$log" "$home" "$OUT/svc-$seed.log"; else echo "$keys" > "$OUT/trial-$seed.keys"; fi
TRIAL
chmod +x "$OUT/trial.sh"
export OUT H APP BIN

section "2. the panel against a hostile engine ($TRIALS trials x 4 modes)"
# The two trials that found the screen-freezing reply (megabyte names in a
# list) before it was fixed; they hang for the full deadline on that code.
for seed in 131 214; do
    line=$("$OUT/trial.sh" $seed mix 60)
    printf '  known case %s: %s\n' "$seed" "$(echo "$line" | cut -d' ' -f3-)"
    case "$line" in *" ok "*) ;; *) fail=1 ;; esac
done
base=100
for mode in mix shaped types transport; do
    seq $base $((base + TRIALS - 1)) | xargs -P "$JOBS" -I{} "$OUT/trial.sh" {} $mode 60 > "$OUT/batch-$mode.txt" 2>&1
    ok=$(grep -c " ok " "$OUT/batch-$mode.txt"); n=$(grep -cE "^[0-9]+ $mode " "$OUT/batch-$mode.txt")
    printf '  %-10s %s of %s ok\n' "$mode" "$ok" "$n"
    if [ "$ok" -ne "$TRIALS" ]; then grep -v " ok " "$OUT/batch-$mode.txt" | head -10; fail=1; fi
    base=$((base + 300))
done

section "2b. the same engine behind the unix socket (the known cases, $TRIALS mixed trials)"
# Everything above reached the stand-in on a TCP port, as an engine before
# 0.9.5 is reached. From 0.9.5 the panel reaches the engine on its unix
# socket, so the same replies have to be survived on that path too.
for seed in 131 214; do
    line=$("$OUT/trial.sh" $seed mix 60 unix)
    printf '  known case %s: %s\n' "$seed" "$(echo "$line" | cut -d' ' -f3-)"
    case "$line" in *" ok "*) ;; *) fail=1 ;; esac
done
seq $base $((base + TRIALS - 1)) | xargs -P "$JOBS" -I{} "$OUT/trial.sh" {} mix 60 unix > "$OUT/batch-unix.txt" 2>&1
ok=$(grep -c " ok " "$OUT/batch-unix.txt"); n=$(grep -cE "^[0-9]+ mix " "$OUT/batch-unix.txt")
printf '  %-10s %s of %s ok\n' "socket" "$ok" "$n"
if [ "$ok" -ne "$TRIALS" ]; then grep -v " ok " "$OUT/batch-unix.txt" | head -10; fail=1; fi

section "2c. something that is not the engine, where the engine should be"
# The engine package says its engine has a socket (the marker). What answers
# on that socket runs as this account, and the panel is told to expect another
# (on the device: root). A second one holds port 8000, which is where a panel
# that fell back would go. The panel walks its pages; both must count nothing.
sq=$(mktemp -d /tmp/p4sq.XXXXXX); mkdir "$sq/engine"; chmod 755 "$sq/engine"; : > "$sq/marker"
me=$(id -u); other=0; [ "$me" -eq 0 ] && other=65534
python3 "$H/chaos_service.py" "unix:$sq/engine/api.sock" 7 shaped > "$OUT/sq-unix.log" 2>&1 & squ=$!; echo $squ >> "$OUT/pids"
python3 "$H/chaos_service.py" 8000 7 shaped > "$OUT/sq-tcp.log" 2>&1 & sqt=$!; echo $sqt >> "$OUT/pids"
for _ in $(seq 1 15); do grep -q "chaos ready" "$OUT/sq-unix.log" 2>/dev/null && break; sleep 0.2; done
sleep 0.4
port8000=yes; grep -q "chaos ready" "$OUT/sq-tcp.log" 2>/dev/null || port8000=no
# How many calls a listener has answered: "unix" or "tcp".
asked() {
    if [ "$1" = unix ]; then curl -s --max-time 2 --unix-socket "$sq/engine/api.sock" http://localhost/__stats
    else curl -s --max-time 2 http://127.0.0.1:8000/__stats; fi |
        python3 -c "import json,sys; print(sum(json.load(sys.stdin).values()))" 2>/dev/null || echo "?"
}
# One walk through the pages. $1 = a name for the log, then environment words.
walk() {
    local tag=$1; shift
    mkdir -p "$OUT/sqhome"; printf 'not-a-real-token' > "$OUT/sqhome/token"
    ( cd "$APP" && env HOME="$OUT/sqhome" SDL_VIDEODRIVER=dummy P4WNP1_TOKEN="$OUT/sqhome/token" \
        P4WNP1_MIRROR_SOCKET="$OUT/sq.sock" P4WNP1_PAGE=status P4WNP1_SHOT=1200 \
        P4WNP1_KEYS="tab,down,enter,y,tab,enter,down,enter,tab,down,enter,y,tab,enter,tab,enter,y,tab,q,esc,tab,down,enter,tab,enter" \
        "$@" perl -e 'alarm 120; exec @ARGV' "$BIN" > "$OUT/sq-$tag.log" 2>&1 )
    local rc=$?
    if bad_log "$OUT/sq-$tag.log"; then echo FINDING; elif [ $rc -eq 142 ]; then echo HANG
    elif [ $rc -ne 0 ]; then echo "EXIT-$rc"; else echo ok; fi
}
# $1 what, $2 the walk's verdict, $3 listener, $4 "none" (it must have been asked nothing) or "some"
judge() {
    local n; n=$(asked "$3"); local good=no
    if [ "$4" = none ]; then [ "$2" = ok ] && [ "$n" = 0 ] && good=yes
    else [ "$2" = ok ] && [ "$n" != "?" ] && [ "$n" -gt 0 ] && good=yes; fi
    printf '  %-58s %s (walk %s, calls %s)\n' "$1" "$([ $good = yes ] && echo pass || echo FAIL)" "$2" "$n"
    [ $good = yes ] || fail=1
}
if ! grep -q "chaos ready" "$OUT/sq-unix.log" 2>/dev/null; then
    echo "  FAIL: the stand-in never started on its socket"; fail=1
else
    v=$(walk wrong-owner P4WNP1_API="unix:$sq/engine/api.sock" P4WNP1_ENGINE_UID=$other P4WNP1_ENGINE_MARKER="$sq/marker")
    judge "a socket that is not the engine's: sent nothing" "$v" unix none
    [ $port8000 = yes ] && judge "...and port 8000 was not asked instead" "$v" tcp none
    v=$(walk engine-down P4WNP1_API="unix:$sq/engine/gone.sock" P4WNP1_ENGINE_UID=$me P4WNP1_ENGINE_MARKER="$sq/marker")
    judge "engine down: the socket's neighbour is sent nothing" "$v" unix none
    [ $port8000 = yes ] && judge "...and whatever holds port 8000 is sent nothing" "$v" tcp none
    # The controls: the same walk reaches the same listeners when it should,
    # so a count of nothing above is the panel refusing, not the walk failing.
    v=$(walk control-socket P4WNP1_API="unix:$sq/engine/api.sock" P4WNP1_ENGINE_UID=$me P4WNP1_ENGINE_MARKER="$sq/marker")
    judge "control: the same socket, expected to be ours, is asked" "$v" unix some
    if [ $port8000 = yes ]; then
        v=$(walk control-port P4WNP1_API="unix:$sq/engine/gone.sock" P4WNP1_ENGINE_UID=$me P4WNP1_ENGINE_MARKER="$sq/no-marker")
        judge "control: no marker (an old engine), so port 8000 is asked" "$v" tcp some
    else
        echo "  NOT RUN: port 8000 is in use on this machine, so the two port checks and their control were skipped"
    fi
fi
kill $squ $sqt 2>/dev/null; wait $squ $sqt 2>/dev/null
rm -rf "$sq"

# A panel that stays up, for the socket tests. $1 = extra environment as KEY=VALUE words.
start_panel() {
    local tag=$1; shift
    mkdir -p "$OUT/$tag"; printf 'test-token-not-a-real-credential' > "$OUT/$tag/token"
    # "cd && env ... &" would background a subshell and record ITS pid, and
    # killing that leaves the panel running. cd first, then one command.
    ( cd "$APP" || exit 1
      env HOME="$OUT/$tag" SDL_VIDEODRIVER=dummy P4WNP1_API=http://127.0.0.1:8098 \
        P4WNP1_TOKEN="$OUT/$tag/token" P4WNP1_MIRROR_SOCKET="$OUT/$tag.sock" "$@" \
        "$BIN" > "$OUT/$tag.log" 2>&1 &
      echo $! >> "$OUT/pids" )
    for _ in $(seq 1 50); do [ -S "$OUT/$tag.sock" ] && break; sleep 0.2; done
    sleep 2
}
python3 tests/fake_service.py 8098 > /dev/null 2>&1 & echo $! >> "$OUT/pids"; disown
sleep 0.6

section "3. the mirror socket against a hostile client"
# On its pages, not behind the welcome tour. The tour swallows keys, so a key
# flood aimed at it says nothing about a flood on a page that redraws itself
# on every key. Whether the tour was already marked as seen used to depend on
# what the sections above happened to leave in the settings file, and so did
# the result.
printf '[application]\ndark_mode=no\nsetup_shown=yes\n' > "$APP/config/p4wnp1_panel.conf"
start_panel mirror
if deadline 300 python3 "$H/mirror_attack.py" "$OUT/mirror.sock" > "$OUT/mirror-attack.txt" 2>&1; then
    grep -E "^(INFO|RESULT)" "$OUT/mirror-attack.txt"
else
    grep -E "^(FAIL|INFO|RESULT)|Error" "$OUT/mirror-attack.txt" | head -20; fail=1
fi
if bad_log "$OUT/mirror.log"; then echo "FAIL: a sanitizer report in the panel during the attack"; fail=1; fi

section "4. the mirror while the one-time password is on screen"
# Not real credentials: made up for this test.
printf 'web_user=admin\nweb_pass=made-up-for-this-test\nwifi_ssid=TestNet\nwifi_psk=made-up-key\n' > "$OUT/creds"
start_panel secret P4WNP1_FIRSTRUN_CREDS="$OUT/creds" P4WNP1_FIRSTRUN_ACK="$OUT/ack"
python3 - "$OUT/secret.sock" "$OUT/ack" <<'PY' || fail=1
import os, socket, sys, time
path, ack = sys.argv[1], sys.argv[2]
def ask(line):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(5); s.connect(path); s.sendall(line.encode() + b"\n")
    buf = b""
    while True:
        try: d = s.recv(65536)
        except socket.timeout: break
        if not d: break
        buf += d
    s.close(); return buf
frame = ask("SCREEN").startswith(b"NO ")
keys = all(ask("KEY " + k).startswith(b"NO ") for k in ["enter", "right", "enter", "esc", "tab", "y"] * 5)
time.sleep(1.5)
unacked = not os.path.exists(ack)
info = ask("INFO").startswith(b"OK ")
for name, ok in [("a frame is refused", frame), ("30 blind keys are refused", keys),
                 ("nothing was acknowledged unseen", unacked), ("INFO still answers", info)]:
    print("  %-34s %s" % (name, "pass" if ok else "FAIL"))
sys.exit(0 if frame and keys and unacked and info else 1)
PY

section "5. the installer card against a misbehaving helper"
mkdir -p "$OUT/eng"; : > "$OUT/eng/p4wnp1-aloa.deb"
printf 'package=p4wnp1-aloa\nversion=9.9.9-1\nsha256=%064d\nsize_kb=4000\ndepends=hostapd dnsmasq-base iw\n' 0 > "$OUT/eng/engine.manifest"
for spec in flood:1 endless:1 longline:1 binary:1 fields:1 fields:0 stderr:1 stderr:0 silent-exit:1 killed:1 hang:1 hang:0 grandchild:1; do
    mode=${spec%%:*}; nopass=${spec##*:}; log=$OUT/inst-$mode-$nopass.log
    keys="enter,enter,enter"; [ "$nopass" = 0 ] && keys="enter,p,w,d,1,enter,enter"
    mkdir -p "$OUT/ihome"
    ( cd "$APP" && HOME=$OUT/ihome SDL_VIDEODRIVER=dummy P4WNP1_API=http://127.0.0.1:1 P4WNP1_TOKEN=$OUT/ihome/none \
        P4WNP1_MIRROR_SOCKET=$OUT/i.sock P4WNP1_ENGINE_DIR=$OUT/eng P4WNP1_ENGINE_INSTALLED="" \
        P4WNP1_ENGINE_MISSING=hostapd P4WNP1_ENGINE_SUDO_NOPASS=$nopass \
        P4WNP1_ENGINE_INSTALL_CMD="/usr/bin/python3 $H/hostile_helper.py $mode 7" \
        P4WNP1_KEYS="$keys,enter,esc,enter,esc,enter,tab,enter,esc" P4WNP1_SHOT=9000 \
        perl -e 'alarm 90; exec @ARGV' "$BIN" > "$log" 2>&1 )
    rc=$?
    verdict=ok
    if bad_log "$log"; then verdict=FINDING; elif [ $rc -eq 142 ]; then verdict=HANG; elif [ $rc -ne 0 ]; then verdict=EXIT-$rc; fi
    pkill -f "hostile_helper.py $mode 7" 2>/dev/null
    printf '  %-12s password %-3s %s\n' "$mode" "$([ "$nopass" = 0 ] && echo yes || echo no)" "$verdict"
    [ "$verdict" = ok ] || fail=1
done

printf '\n%s\n' "$([ $fail -eq 0 ] && echo 'HOSTILE-INPUT TESTS PASS' || echo 'HOSTILE-INPUT FAILURES')"
exit $fail
