#!/usr/bin/env python3
"""Drive the panel on a real Cardputer Zero through its own keyboard node.

Runs ON the device, as root (writing to /dev/input/eventN needs it). Key
events written to the TCA8418's evdev node reach every reader of that node,
exactly as a physical press does, so the panel's whole input path -- evdev
read, map_evdev_key, the shortcut router, the page handlers -- is exercised.
Nothing here talks to the panel any other way.

Usage: inject.py <scenario-file> <out-dir>

Scenario lines (one per line, '#' comments):
  launch                    open P4wnP1 from the launcher (refuses if the
                            launcher's centre tile is not the P4wnP1 tile)
  quit                      walk back to Status and hold ESC to exit
  key NAME [HOLD_MS]        press and release a key (see KEYS)
  wait MS
  shot LABEL                save the framebuffer as LABEL.raw
  expect-change A B [WHY]   frames A and B must differ below the titlebar
  expect-same A B [WHY]     frames A and B must match below the titlebar
  expect-running            the panel process must be alive
  require-no-computer       abort unless the USB gadget is unenumerated
"""
import os
import struct
import subprocess
import sys
import time

W, H, STRIDE = 320, 170, 640
TITLEBAR_ROWS = 22  # the clock and battery live here; never compare them

KEYS = {
    "esc": 1, "shift": 42, "tab": 15, "enter": 28, "space": 57, "backspace": 14,
    "delete": 111, "help": 138, "sysrq": 99,
    "up": 103, "down": 108, "left": 105, "right": 106,
    "1": 2, "2": 3, "3": 4, "4": 5, "5": 6, "6": 7, "7": 8, "8": 9,
    "q": 16, "w": 17, "e": 18, "r": 19, "t": 20, "y": 21, "u": 22, "i": 23,
    "o": 24, "p": 25, "a": 30, "s": 31, "d": 32, "f": 33, "g": 34, "h": 35,
    "j": 36, "k": 37, "l": 38, "z": 44, "x": 45, "c": 46, "v": 47, "b": 48,
    "n": 49, "m": 50,
}

EV_SYN, EV_KEY = 0, 1
failures = []


def find_keyboard():
    block = {}
    with open("/proc/bus/input/devices") as f:
        for line in f.read().split("\n"):
            if line.startswith("N: Name="):
                block = {"name": line.split("=", 1)[1].strip('"')}
            elif line.startswith("H: Handlers=") and block.get("name") == "tca8418c":
                for h in line.split("=", 1)[1].split():
                    if h.startswith("event"):
                        return "/dev/input/" + h
    sys.exit("tca8418c keyboard not found")


KBD = open(find_keyboard(), "wb", buffering=0)


def emit(etype, code, value):
    KBD.write(struct.pack("qqHHi", 0, 0, etype, code, value))


def press(name, hold_ms=60):
    code = KEYS[name]
    emit(EV_KEY, code, 1)
    emit(EV_SYN, 0, 0)
    time.sleep(hold_ms / 1000.0)
    emit(EV_KEY, code, 0)
    emit(EV_SYN, 0, 0)
    time.sleep(0.25)  # let the panel render and finish any RPC the key made


def grab():
    with open("/dev/fb0", "rb") as f:
        return f.read(STRIDE * H)


def panel_running():
    return subprocess.run(["pgrep", "-x", "p4wnp1_panel"],
                          stdout=subprocess.DEVNULL).returncode == 0


def diff_pixels(a, b):
    n = 0
    for y in range(TITLEBAR_ROWS, H):
        ra = a[y * STRIDE:y * STRIDE + W * 2]
        rb = b[y * STRIDE:y * STRIDE + W * 2]
        if ra != rb:
            n += sum(1 for i in range(0, W * 2, 2) if ra[i:i + 2] != rb[i:i + 2])
    return n


def lock_banner_signature(frame):
    # "Press TAB to unlock", top left of the lock screen. The wallpaper under
    # the rest of the frame can change; the banner text does not.
    return b"".join(frame[y * STRIDE:y * STRIDE + 170 * 2] for y in range(3, 18))


def matches(a, b, ratio):
    same = sum(1 for i in range(0, len(a), 2) if a[i:i + 2] == b[i:i + 2])
    return same >= ratio * (len(a) // 2)


def centre_tile_signature(frame):
    # The launcher draws the selected app in a framed tile at the centre.
    # Hash a band through it; compared against a reference taken with the
    # P4wnP1 tile selected, so 'launch' never opens some other app.
    rows = [frame[y * STRIDE + 120 * 2:y * STRIDE + 200 * 2] for y in range(40, 120, 4)]
    return b"".join(rows)


def main():
    scenario, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    frames = {}
    here = os.path.dirname(os.path.abspath(__file__))
    ref_path = os.path.join(here, "launcher_p4wnp1_selected.raw")

    for raw in open(scenario):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        cmd, args = parts[0], parts[1:]
        print("  >", line, flush=True)

        if cmd == "launch":
            # Always start from a cold panel on Status. Driving a panel that
            # was left on some other page sends every key to the wrong screen,
            # and on this app several letters are destructive on some page.
            if panel_running():
                print("    panel already open: closing it first")
                for _ in range(3):
                    press("esc")
                press("esc", hold_ms=1200)
                for _ in range(20):
                    if not panel_running():
                        break
                    time.sleep(0.25)
                if panel_running():
                    sys.exit("ABORT: could not close the running panel; refusing to drive an unknown page")
                time.sleep(1.0)
            frame = grab()
            if not any(frame):
                # The launcher blanks the panel when idle (backlight 0, frame
                # cleared). Shift wakes it and is a modifier, so it cannot
                # open or change anything.
                print("    launcher asleep: waking it with Shift")
                press("shift")
                for _ in range(30):  # it fades back in; wait for real pixels
                    time.sleep(0.2)
                    frame = grab()
                    if any(frame):
                        break
                time.sleep(0.4)
                frame = grab()
            lock_ref = os.path.join(here, "lock_screen.raw")
            if os.path.exists(lock_ref) and matches(lock_banner_signature(frame),
                                                    lock_banner_signature(open(lock_ref, "rb").read()), 0.9):
                # The idle lock asks for Tab and nothing else; it is pressed
                # only when that banner is on screen, never on the launcher.
                print("    lock screen: pressing Tab as it asks")
                press("tab")
                time.sleep(1.5)
                frame = grab()
            # The lock is two steps: Tab, then "Press ENTER to unlock". Enter
            # is pressed only while that second banner is showing -- on the
            # launcher Enter would open whichever app is selected.
            lock2_ref = os.path.join(here, "lock_screen_enter.raw")
            if os.path.exists(lock2_ref) and matches(lock_banner_signature(frame),
                                                     lock_banner_signature(open(lock2_ref, "rb").read()), 0.9):
                print("    lock screen step 2: pressing Enter as it asks")
                press("enter")
                time.sleep(1.5)
                frame = grab()
            if os.path.exists(ref_path):
                ref = open(ref_path, "rb").read()
                want = centre_tile_signature(ref)
                # Walk the carousel one tile at a time until P4wnP1 is centred.
                # Only arrows are sent while searching: they move the
                # selection and open nothing.
                for step in range(40):
                    if matches(centre_tile_signature(frame), want, 0.9):
                        break
                    if step == 0:
                        print("    launcher is on another app: stepping right to P4wnP1")
                    press("right")
                    time.sleep(0.5)
                    frame = grab()
                a, b = centre_tile_signature(frame), want
                same = sum(1 for i in range(0, len(a), 2) if a[i:i + 2] == b[i:i + 2])
                if same < 0.9 * (len(a) // 2):
                    with open(os.path.join(out, "abort_launcher.raw"), "wb") as f:
                        f.write(frame)
                    sys.exit(f"ABORT: launcher centre tile is not P4wnP1 ({same}/{len(a) // 2} px match); "
                             "select it and rerun")
            press("enter")
            for _ in range(40):
                if panel_running():
                    break
                time.sleep(0.25)
            if not panel_running():
                sys.exit("ABORT: panel did not start")
            time.sleep(2.0)  # first fetch + draw
        elif cmd == "quit":
            for _ in range(3):
                press("esc")
            press("esc", hold_ms=1200)
            time.sleep(1.0)
            if panel_running():
                failures.append("hold-ESC on Status did not exit the panel")
        elif cmd == "key":
            press(args[0], int(args[1]) if len(args) > 1 else 60)
        elif cmd == "wait":
            time.sleep(int(args[0]) / 1000.0)
        elif cmd == "shot":
            frames[args[0]] = grab()
            with open(os.path.join(out, args[0] + ".raw"), "wb") as f:
                f.write(frames[args[0]])
        elif cmd in ("expect-change", "expect-same"):
            a, b = args[0], args[1]
            why = " ".join(args[2:]) or f"{a} vs {b}"
            n = diff_pixels(frames[a], frames[b])
            ok = (n > 0) if cmd == "expect-change" else (n == 0)
            print(f"    {'PASS' if ok else 'FAIL'}: {why} ({n} px differ)")
            if not ok:
                failures.append(why)
        elif cmd == "require-no-computer":
            # For scenarios that start a real payload: refuse to run while a
            # computer is enumerating the gadget, so a test never types into it.
            import glob
            states = [open(f).read().strip() for f in glob.glob("/sys/class/udc/*/state")]
            if any(st in ("configured", "suspended") for st in states):
                sys.exit("ABORT: a computer is connected to the USB gadget; this scenario only runs unplugged")
            print(f"    ok: no computer on the gadget ({', '.join(states) or 'no UDC'})")
        elif cmd == "expect-running":
            if not panel_running():
                failures.append("panel is not running (crashed?)")
                print("    FAIL: panel is not running")
            else:
                print("    PASS: panel alive")
        else:
            sys.exit(f"unknown scenario command: {cmd}")

    print()
    if failures:
        print(f"E2E FAIL ({len(failures)}):")
        for f in failures:
            print("  -", f)
        sys.exit(1)
    print("E2E PASS")


if __name__ == "__main__":
    main()
