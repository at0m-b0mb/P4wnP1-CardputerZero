#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
#
# Stands in for the root install helper and misbehaves, for
# ../../../test-hostile.sh. It only prints; it installs and changes nothing.
#
#   hostile_helper.py <flood|endless|longline|binary|fields|stderr|silent-exit|killed|hang|grandchild> [seed]
import os, sys, time, random
mode = sys.argv[1]; r = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
w = sys.stdout.buffer.write
def flush(): sys.stdout.buffer.flush()
try: sys.stdin.buffer.read()   # the password, if one was sent: read it and say nothing
except Exception: pass
if mode == "flood":
    w(b"P4 hello\n")
    for i in range(200000): w(b"P4 pm pkg%d %d Installing something with a long description here\n" % (i, i % 150))
    w(b"P4 done 9.9.9-1\n")
elif mode == "endless":
    # Never stops and never pauses: faster than the panel can read.
    line = b"P4 step 3 9 Unpacking the engine\n" * 512
    try:
        while True:
            sys.stdout.buffer.write(line)
    except BrokenPipeError:
        pass
elif mode == "longline":
    w(b"P4 hello\nP4 fail apt " + b"X" * 3000000 + b"\n"); w(b"P4 pm " + b"Y" * 2000000)
elif mode == "binary":
    w(os.urandom(300000)); w(b"\nP4 \x00\xff\xfe\nP4\n P4  \nP4 pm\nP4 dl\nP4 step\nP4 fail\nP4 done\nP4 reboot\nP4 missing\n")
elif mode == "fields":
    words = [b"", b"%s%n", b"-1", b"99999999999999999999", b"\xf0\x9f", b"A" * 5000, b"../../x", b"1e9", b"0x10", b"\t", b"hello", b"done", b"install", b"update", b"start"]
    kinds = [b"hello", b"missing", b"step", b"dl", b"pm", b"done", b"reboot", b"fail", b"bogus"]
    for i in range(20000):
        w(b"P4 " + r.choice(kinds) + b" " + b" ".join(r.choice(words) for _ in range(r.randrange(0, 5))) + r.choice([b"\n", b"\r\n", b"\n\n"]))
elif mode == "stderr":
    sys.stderr.buffer.write(b"Sorry, try again.\n" * 100000 + os.urandom(100000)); sys.stderr.buffer.flush(); sys.exit(1)
elif mode == "silent-exit":
    sys.exit(r.choice([0, 1, 2, 126, 127, 255]))
elif mode == "killed":
    flush(); os.kill(os.getpid(), 9)
elif mode == "hang":
    w(b"P4 hello\nP4 step install\n"); flush(); time.sleep(600)
elif mode == "grandchild":
    w(b"P4 hello\n"); flush()
    if os.fork() == 0: time.sleep(600); os._exit(0)   # keeps the pipes open after the parent exits
    sys.exit(0)
flush()
