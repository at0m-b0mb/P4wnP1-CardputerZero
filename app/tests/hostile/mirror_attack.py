#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
#
# A hostile client for the panel's mirror socket (a local unix socket), for
# ../../../test-hostile.sh. It sends what the engine never would, stalls,
# floods and hangs up, and after each of those asks whether the panel still
# answers.
#
#   mirror_attack.py <socket path>
import os, socket, sys, time, threading
path = sys.argv[1]
results = []
refused = [0]
def conn(timeout=4.0):
    # A full backlog (the server listens with 4) refuses; a real client retries.
    for attempt in range(400):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(timeout)
        try: s.connect(path); return s
        except (ConnectionRefusedError, BlockingIOError, socket.timeout):
            refused[0] += 1; s.close(); time.sleep(0.05)
    raise ConnectionRefusedError("refused 400 times in a row")
def ask(line, timeout=4.0, raw=False):
    s = conn(timeout)
    try:
        s.sendall(line if raw else line.encode() + b"\n")
        buf = b""
        while True:
            try: d = s.recv(65536)
            except socket.timeout: break
            if not d: break
            buf += d
        return buf
    finally: s.close()
def alive(tag, timeout=4.0):
    t = time.time()
    try: r = ask("INFO", timeout=timeout)
    except Exception as e: r = repr(e).encode()
    dt = time.time() - t
    ok = r.startswith(b"OK ") and b'"kind":"lcd"' in r
    results.append((tag, ok, round(dt, 2), r[:60]))
    print(("PASS " if ok else "FAIL ") + tag, "| INFO answered in %.2fs" % dt, "" if ok else r[:80]); sys.stdout.flush()
    return ok
def check(tag, cond, detail=b""):
    results.append((tag, cond, 0, detail)); print(("PASS " if cond else "FAIL ") + tag, detail[:90]); sys.stdout.flush()

alive("baseline")
r = ask("SCREEN"); check("SCREEN returns a PNG", r.startswith(b"OK ") and b"\x89PNG" in r[:40], r[:20])
r = ask("KEY tab"); check("KEY tab accepted", r == b"OK\n", r)
for name in ["", " ", "tab ", "TAB", "tabx", "f" * 120, "é", "\x00", "tab\x00", "../x", "%s%n", "65", "0", "-1", "tab,tab", "printscreen", "sysrq", "power"]:
    r = ask("KEY " + name); check("KEY %r handled" % name[:12], r in (b"OK\n", b"ERR no such key\n", b"ERR dropped (ui busy)\n") or r == b"", r)
r = ask(b"A" * 127 + b"\n", raw=True); check("127-byte line", r == b"ERR unknown command\n", r)
r = ask(b"A" * 128 + b"\n", raw=True); check("128-byte line is cut off without a reply", r == b"", r)
try:
    s = conn(); s.sendall(b"KEY " + b"x" * 100000); 
    try: s.sendall(b"y" * 4000000)
    except Exception: pass
    s.close()
except Exception as e: print("  (big write ended:", repr(e)[:60], ")")
alive("after a 4 MB line with no newline")
ask(b"\x00\xff\xfe\n\n\n\r\n", raw=True); ask(b"SCREEN\r\n", raw=True); ask(b"SCREEN\x00\n", raw=True); ask(b"INFO \n", raw=True)
alive("after binary and near-miss commands")
# connect and hang up at once, many times
for _ in range(300):
    s = conn(); s.close()
alive("after 300 connect-and-close")
# ask for a frame and hang up without reading it (the write hits a closed peer)
for _ in range(60):
    s = conn(); s.sendall(b"SCREEN\n"); s.close()
alive("after 60 SCREEN-then-hang-up")
# slow readers: ask for the frame, never read it
slow = []
for _ in range(5):
    s = conn(); s.sendall(b"SCREEN\n"); slow.append(s)
alive("with 5 clients that never read their frame (bounded: 2 s each)", timeout=20)
for s in slow: s.close()
# silent clients: connect, send nothing. The server is one-at-a-time with a 2 s read timeout.
t0 = time.time(); silent = [conn(30) for _ in range(8)]
ok = alive("behind 8 silent clients (bounded: 2 s each)", timeout=30)
print("  -> waited %.1fs behind them" % (time.time() - t0))
for s in silent: s.close()
# sustained silent flood from threads, while a legitimate client keeps asking
stop = False
def flood():
    while not stop:
        try: s = conn(5); time.sleep(2.2); s.close()
        except Exception: time.sleep(0.05)
ths = [threading.Thread(target=flood, daemon=True) for _ in range(12)]
for t in ths: t.start()
time.sleep(1.0); worst = 0.0; fails = 0
for i in range(4):
    t = time.time()
    try: r = ask("INFO", timeout=30)
    except Exception as e: r = b""
    dt = time.time() - t; worst = max(worst, dt); fails += 0 if r.startswith(b"OK ") else 1
stop = True
print("INFO  during a 12-thread silent flood: worst wait %.1fs, %d of 4 unanswered" % (worst, fails)); sys.stdout.flush()
time.sleep(3)
# key flood. The one Tab that was accepted at the top left the panel on Cable,
# which lays its rows out again each time the cursor moves: every key here
# costs a redraw, and the frame asked for at the end waits behind them.
acc = drop = other = 0
for i in range(400):
    r = ask("KEY down", timeout=2)
    if r == b"OK\n": acc += 1
    elif r.startswith(b"ERR dropped"): drop += 1
    else: other += 1
print("INFO  400 KEY down: %d accepted, %d dropped (queue cap), %d other" % (acc, drop, other))
alive("after a 400-key flood")
t = time.time(); r = ask("SCREEN", timeout=6); dt = time.time() - t
check("SCREEN still returns a PNG at the end", r.startswith(b"OK ") and b"\x89PNG" in r[:40], r[:30])
print("INFO  that frame, behind the keys still queued, took %.2fs (the mirror waits 1.5 s)" % dt)
print("INFO  connections refused by the full backlog and retried: %d" % refused[0])
bad = [x for x in results if not x[1]]
print("\nRESULT: %d checks, %d failed" % (len(results), len(bad)))
sys.exit(1 if bad else 0)
