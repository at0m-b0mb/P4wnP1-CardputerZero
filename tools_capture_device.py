#!/usr/bin/env python3
"""Capture panel screens from a REAL CardputerZero, pixel for pixel.

    python3 -I tools_capture_device.py --ssh user@device [--key FILE]
                                       [--out app/screenshot] KEYS...

Each argument is either a key to press on the device, or `@name` to save the
screen as <out>/<name>.png. For example:

    tab tab @cable-light  D @cable-disk  enter @cable-confirm  n

`watch:PREFIX:SECONDS` saves every NEW screen for that long as PREFIX-01.png,
PREFIX-02.png... -- for the walkthrough, where the engine refuses remote keys
while the admin password is on screen, so the owner presses them by hand.

Frames are read straight from /dev/fb0 (320x170, RGB565) over SSH, so they
are exactly what the LCD shows -- including the first-run password page,
which the web mirror deliberately withholds. Only use this on a device whose
credentials you are about to rotate. Keys go through the engine's own
/api/v1/panel/press, authenticated with the panel's token, on the device.
"""
import argparse, os, shlex, subprocess, sys, time

from PIL import Image

W, H = 320, 170


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ssh", default=os.environ.get("P4E2E_DEVICE"), required="P4E2E_DEVICE" not in os.environ)
    ap.add_argument("--key", default=os.path.expanduser("~/.ssh/id_ed25519"))
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                  "app", "screenshot"))
    ap.add_argument("--settle", type=float, default=0.9, help="seconds after a key")
    ap.add_argument("steps", nargs="+")
    a = ap.parse_args()

    ssh = ["ssh", "-o", "BatchMode=yes", "-o", "LogLevel=ERROR",
           "-o", "StrictHostKeyChecking=yes", "-i", a.key, a.ssh]

    def press(k):
        body = '{"key":%s}' % ('"%s"' % k.replace('"', ''))
        cmd = ("curl -s -o /dev/null -w '%{http_code}' -X POST "
               "-H \"Authorization: Bearer $(cat ~/.config/p4wnp1_panel/token)\" "
               "-H 'Content-Type: application/json' --data " + shlex.quote(body) +
               " http://127.0.0.1:8000/api/v1/panel/press")
        code = subprocess.run(ssh + [cmd], capture_output=True, text=True).stdout.strip()
        if code != "200":
            sys.exit(f"key {k!r}: HTTP {code}")
        time.sleep(a.settle)

    def grab():
        raw = subprocess.run(ssh + [f"head -c {W * H * 2} /dev/fb0"],
                             capture_output=True).stdout
        if len(raw) != W * H * 2:
            sys.exit(f"short framebuffer read: {len(raw)} bytes")
        return raw

    def shot(name, raw=None):
        raw = raw or grab()
        img = Image.new("RGB", (W, H))
        px = img.load()
        for y in range(H):
            for x in range(W):
                i = (y * W + x) * 2
                v = raw[i] | (raw[i + 1] << 8)
                px[x, y] = (((v >> 11) & 31) * 255 // 31,
                            ((v >> 5) & 63) * 255 // 63,
                            (v & 31) * 255 // 31)
        path = os.path.join(a.out, name + ".png")
        img.save(path)
        print("saved", path)

    os.makedirs(a.out, exist_ok=True)
    for s in a.steps:
        if s.startswith("@"):
            shot(s[1:])
        elif s.startswith("watch:"):
            _, prefix, secs = s.split(":")
            end, last, n = time.time() + float(secs), None, 0
            print(f"watching for {secs}s -- press the keys on the device now")
            while time.time() < end:
                raw = grab()
                # The clock in the top bar ticks; compare below it.
                body = raw[W * 2 * 22:]
                if body != last:
                    time.sleep(0.4)       # let a page finish drawing
                    raw = grab()
                    body = raw[W * 2 * 22:]
                    n += 1
                    shot(f"{prefix}-{n:02d}", raw)
                    last = body
                time.sleep(0.3)
        elif s.startswith("wait"):
            time.sleep(float(s[4:] or 1))
        else:
            press(s)


if __name__ == "__main__":
    main()
