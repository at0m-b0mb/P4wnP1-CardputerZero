#!/usr/bin/env python3
# Convert raw RGB565 framebuffer dump (320x170, 640 bytes/row) to PNG.
import sys, struct, os, zlib

W, H, STRIDE = 320, 170, 640
raw = open(sys.argv[1], 'rb').read()
if len(raw) < STRIDE * H:
    sys.exit(f"short: {len(raw)} < {STRIDE*H}")

# RGB565 LE -> RGB888
rgb888 = bytearray(W*H*3)
o = 0
for y in range(H):
    row = raw[y*STRIDE : y*STRIDE + W*2]
    for x in range(W):
        lo = row[x*2]; hi = row[x*2+1]
        px = (hi << 8) | lo
        r = (px >> 11) & 0x1F
        g = (px >> 5)  & 0x3F
        b =  px        & 0x1F
        rgb888[o]   = (r << 3) | (r >> 2)
        rgb888[o+1] = (g << 2) | (g >> 4)
        rgb888[o+2] = (b << 3) | (b >> 2)
        o += 3

# Minimal PNG writer
def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

ihdr = struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)
scanlines = bytearray()
for y in range(H):
    scanlines.append(0)
    scanlines.extend(rgb888[y*W*3:(y+1)*W*3])
idat = zlib.compress(bytes(scanlines), 9)
with open(sys.argv[2], "wb") as f:
    f.write(b"\x89PNG\r\n\x1a\n")
    f.write(chunk(b"IHDR", ihdr))
    f.write(chunk(b"IDAT", idat))
    f.write(chunk(b"IEND", b""))
print(f"wrote {sys.argv[2]}")
