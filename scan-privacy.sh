#!/usr/bin/env bash
# Does this repo leak anything about the machine or the person building it?
#
# Run before pushing, and before putting device screenshots anywhere. It reads
# bytes and prints how many, because a scanner that silently matched nothing
# and a scanner that read nothing look identical in their output -- and the
# second one is the dangerous one.
#
# It checks the working tree, the whole git history (a public repo publishes
# that too, so deleting a file is not removing it), image metadata, and any
# built .deb (unpacked, in app/dist and engine/dist).
set -uo pipefail
cd "$(dirname "$0")"

python3 - "$@" <<'PY'
import re, subprocess, sys, os, glob

RULES = [
    ("mac username",   rb"b0mba[_-]?at0mica",                      True),
    ("personal email", rb"[A-Za-z0-9._%+-]+@(?:gmail|outlook|yahoo|icloud|proton)\.[a-z]+", True),
    ("home path",      rb"/Users/[A-Za-z0-9._-]+|/home/(?!pi\b)[A-Za-z0-9._-]+", True),
    ("hostname",       rb"[A-Za-z0-9-]+\.local\b",                 True),
    ("MAC address",    rb"(?<![0-9A-Fa-f:])(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:])", True),
    ("private key",    rb"BEGIN (?:RSA |OPENSSH |EC |DSA )?PRIVATE KEY", True),
    ("github token",   rb"gh[pousr]_[A-Za-z0-9]{20,}",             True),
    ("aws key",        rb"AKIA[0-9A-Z]{16}",                       True),
    # Advisory: legitimate as placeholders and test data, worth a human look.
    #
    # Must be a full dotted quad in a private range. An earlier version of
    # this pattern allowed a partial tail, which matched the library version
    # "10.1.1" in CMakeLists while MISSING the real 192.168.1.10 in
    # deploy.sh -- noisy and blind at the same time, which is how a scanner
    # earns being ignored.
    ("private IPv4",   rb"\b(?:192\.168\.\d{1,3}\.\d{1,3}"
                       rb"|10\.\d{1,3}\.\d{1,3}\.\d{1,3}"
                       rb"|172\.(?:1[6-9]|2\d|3[01])\.\d{1,3}\.\d{1,3})\b", False),
]

# Sections that read nothing. Each one makes the whole run fail: it used to
# print REFUSING and then end "CLEAN", exit 0, which is the silent pass this
# script exists to prevent.
REFUSED = []

def scan(label, items):
    """items: list of (name, bytes)"""
    total = sum(len(b) for _, b in items)
    fatal, advisory = [], []
    for name, data in items:
        for rule, pat, is_fatal in RULES:
            for m in re.finditer(pat, data):
                found = m.group().decode("utf-8", "replace")
                (fatal if is_fatal else advisory).append((rule, name, found))
    print(f"  {label}: {len(items)} items, {total} bytes")
    if total == 0:
        print(f"  REFUSING TO REPORT on {label}: read 0 bytes")
        REFUSED.append(label)
        return None, None
    return fatal, advisory

def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except Exception:
        return b""

print("Privacy scan\n")

# 1. tracked working tree
tracked = subprocess.run(["git", "ls-files"], capture_output=True, text=True).stdout.split()
f1, a1 = scan("working tree", [(p, read(p)) for p in tracked])

# 2. every blob in history
oids = subprocess.run(["git", "rev-list", "--objects", "--all"],
                      capture_output=True, text=True).stdout.splitlines()
blobs = []
for line in oids:
    oid = line.split()[0]
    t = subprocess.run(["git", "cat-file", "-t", oid], capture_output=True, text=True).stdout.strip()
    if t == "blob":
        b = subprocess.run(["git", "cat-file", "-p", oid], capture_output=True).stdout
        blobs.append((f"history:{oid[:8]}", b))
f2, a2 = scan("git history", blobs)

# 3. commit metadata
meta = subprocess.run(["git", "log", "--all", "--format=%an <%ae>%n%cn <%ce>"],
                      capture_output=True, text=True).stdout
ids = sorted(set(l for l in meta.splitlines() if l.strip()))
f3, a3 = scan("commit identities", [("identities", meta.encode())])
print("    identities used:")
for i in ids:
    print(f"      {i}")

# 4. any built package, both of them, read as what they INSTALL.
#
# A .deb is an ar archive of compressed tarballs, so its raw bytes are xz or
# zstd output and no pattern can ever match them: this section used to "scan"
# the panel package and find nothing whatever was inside. Each package is
# unpacked here (no dpkg-deb on macOS: ar is a trivial format and the members
# are tarballs) and every file in its control and data members is scanned. A
# member that cannot be opened is a 0-byte read for that package, so the run
# refuses rather than calling it clean.
import io, tarfile, shutil

def ar_members(blob):
    if not blob.startswith(b"!<arch>\n"):
        return None
    pos, out = 8, []
    while pos + 60 <= len(blob):
        hdr = blob[pos:pos + 60]
        name = hdr[:16].decode("ascii", "replace").strip().rstrip("/")
        size = int(hdr[48:58].decode("ascii").strip() or 0)
        out.append((name, blob[pos + 60:pos + 60 + size]))
        pos += 60 + size + (size & 1)
    return out

def untar(member, data):
    if member.endswith(".zst"):
        if not shutil.which("zstd"):
            return None
        data = subprocess.run(["zstd", "-dc"], input=data, capture_output=True).stdout
        if not data:
            return None
        mode = "r:"
    elif member.endswith((".xz", ".gz", ".bz2")):
        mode = "r:*"
    elif member.endswith(".tar"):
        mode = "r:"
    else:
        return None
    try:
        with tarfile.open(fileobj=io.BytesIO(data), mode=mode) as tf:
            return [(m.name, tf.extractfile(m).read()) for m in tf.getmembers() if m.isfile()]
    except (tarfile.TarError, EOFError, OSError):
        return None

def deb_items(path):
    members = ar_members(read(path))
    if not members:
        print(f"    {path}: not an ar archive")
        return [], False
    items, ok = [], True
    for member, data in members:
        if not member.startswith(("control.tar", "data.tar")):
            continue
        files = untar(member, data)
        if files is None:
            print(f"    {path}: cannot unpack {member}")
            ok = False
            continue
        items += [(f"{path}:{member}:{n}", b) for n, b in files]
    return items, ok

# engine/dist holds the engine .debs; it is a build directory, so not tracked,
# and its packages carry the payload and binaries that go onto a device.
pkg_items, pkg_ok = [], True
debs = sorted(glob.glob("app/dist/*.deb") + glob.glob("engine/dist/*.deb"))
for p in debs:
    items, ok = deb_items(p)
    pkg_items += items
    pkg_ok = pkg_ok and ok and bool(items)
f4, a4 = scan("built packages", pkg_items) if debs else ([], [])
if debs and not pkg_ok and "built packages" not in REFUSED:
    print("  REFUSING TO REPORT on built packages: a package could not be read")
    REFUSED.append("built packages")
# Anything else in engine/dist (checksums, notes), as bytes.
others = [p for p in sorted(glob.glob("engine/dist/*")) if os.path.isfile(p) and not p.endswith(".deb")]
f5, a5 = scan("engine/dist other files", [(p, read(p)) for p in others]) if others else ([], [])

fatal = sum([x or [] for x in (f1, f2, f3, f4, f5)], [])
advisory = sum([x or [] for x in (a1, a2, a3, a4, a5)], [])

print()
if advisory:
    seen = set()
    print("  Advisory (placeholders and test data are fine; check they are):")
    for rule, where, found in advisory:
        key = (rule, found)
        if key in seen:
            continue
        seen.add(key)
        print(f"    [{rule}] {found}  ({where})")
    print()

if fatal:
    print(f"  {len(fatal)} THING(S) THAT MUST NOT BE PUBLIC:")
    for rule, where, found in fatal:
        print(f"    [{rule}] {found}  ({where})")
    print("\n  If any of these is already pushed, removing the file is NOT enough:")
    print("  a public repo publishes its history. The credential must be rotated")
    print("  and the history rewritten.")
    sys.exit(1)

if REFUSED:
    print("  NOT CLEAN: nothing was read from " + ", ".join(REFUSED) + ".")
    print("  A scan that read nothing has proved nothing; fix that and run again.")
    sys.exit(2)

print("  CLEAN: nothing identifying the machine or the person.")
PY
