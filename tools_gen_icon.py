#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
"""
Draw the P4wnP1 icon: a gold chess pawn wearing a crown, standing on a
board, on a black tile with a gold rim.

P4wnP1 reads "pawn", and a pawn that reaches the far rank is promoted to
whatever piece it needs. That is what the gadget does on the USB cable: it
becomes the keyboard, the network card or the drive the moment calls for.
The crown sits at a tilt because the promotion has only just happened.
The same board is the panel's own design language (docs/UI.md).

    python3 -I tools_gen_icon.py

Writes app/assets/images/store-icon.png (256, the store listing) and
p4wnp1_panel.png, p4wnp1_panel_100.png (100) and p4wnp1_panel_80.png (80)
for the APPLaunch launcher. check-store-manifest.py requires the store icon
and the launcher icon to match, so they are always written together.
Drawn at 1024 and reduced, so every edge is anti-aliased at every size.
"""
import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent
OUT = ROOT / "app" / "assets" / "images"

S = 1024
GOLD_TOP = (250, 226, 150)   # light catching the top
GOLD_MID = (220, 178, 76)
GOLD_LOW = (150, 106, 26)    # brass in shadow
CROWN_TOP = (255, 240, 182)
CROWN_LOW = (214, 160, 52)
TILE_IN = (34, 29, 20)       # a warm black, lit from behind the piece
TILE_OUT = (3, 3, 3)
SQ_GOLD = (92, 72, 30)       # the board's light squares, gold in shadow
SQ_DARK = (20, 17, 12)


def vertical(top, mid, low, y0=0, y1=S):
    g = Image.new("RGB", (1, S))
    for y in range(S):
        t = min(1.0, max(0.0, (y - y0) / max(1, (y1 - y0))))
        if t < 0.45:
            a, b, u = top, mid, t / 0.45
        else:
            a, b, u = mid, low, (t - 0.45) / 0.55
        g.putpixel((0, y), tuple(round(a[i] + (b[i] - a[i]) * u) for i in range(3)))
    return g.resize((S, S))


def radial_tile():
    small = 256
    im = Image.new("RGB", (small, small))
    cx, cy = (small - 1) / 2, small * 0.40
    for y in range(small):
        for x in range(small):
            r = min(1.0, math.hypot(x - cx, y - cy) / (small * 0.66))
            im.putpixel((x, y), tuple(round(TILE_IN[i] + (TILE_OUT[i] - TILE_IN[i]) * r) for i in range(3)))
    return im.resize((S, S), Image.BICUBIC)


def board(inner):
    """Two ranks of a chessboard in perspective, under the pawn's feet."""
    im = Image.new("RGB", (S, S), (0, 0, 0))
    m = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(im)
    dm = ImageDraw.Draw(m)
    vx, vy = 512, 120              # vanishing point
    rows = [(800, 872), (872, 960), (960, 1060)]
    cols = 9
    span_at = lambda y: 1500 * (y - vy) / (1000 - vy)
    for r, (y0, y1) in enumerate(rows):
        for c in range(cols):
            u0, u1 = (c - cols / 2) / cols, (c + 1 - cols / 2) / cols
            pts = [(vx + u0 * span_at(y0), y0), (vx + u1 * span_at(y0), y0),
                   (vx + u1 * span_at(y1), y1), (vx + u0 * span_at(y1), y1)]
            d.polygon(pts, fill=SQ_GOLD if (r + c) % 2 == 0 else SQ_DARK)
            dm.polygon(pts, fill=255)
    # fade the board into the dark toward the horizon and the sides
    fade = Image.new("L", (S, S), 0)
    fd = ImageDraw.Draw(fade)
    for y in range(780, S):
        fd.line([(0, y), (S, y)], fill=round(255 * min(1.0, (y - 780) / 140)))
    side = Image.new("L", (S, S), 0)
    for x in range(S):
        v = 1.0 - min(1.0, abs(x - 512) / 470) ** 2
        ImageDraw.Draw(side).line([(x, 0), (x, S)], fill=round(255 * v))
    mask = ImageChops.multiply(ImageChops.multiply(m, fade), ImageChops.multiply(side, inner))
    return im, mask


def pawn_mask():
    m = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(m)
    cx = 512
    # base: two turned steps
    d.rounded_rectangle([cx - 250, 792, cx + 250, 856], radius=28, fill=255)
    d.rounded_rectangle([cx - 206, 748, cx + 206, 800], radius=22, fill=255)
    # body: a concave taper from the collar down to the base
    left, right = [], []
    for i in range(41):
        t = i / 40
        y = 488 + t * (762 - 488)
        half = 74 + (192 - 74) * (t ** 1.8)
        left.append((cx - half, y))
        right.append((cx + half, y))
    d.polygon(left + right[::-1], fill=255)
    # collar and neck
    d.rounded_rectangle([cx - 136, 456, cx + 136, 500], radius=22, fill=255)
    d.rounded_rectangle([cx - 80, 420, cx + 80, 466], radius=14, fill=255)
    # head
    d.ellipse([cx - 124, 206, cx + 124, 448], fill=255)
    # turned grooves: thin cuts where the lathe's parts meet
    cut = Image.new("L", (S, S), 0)
    dc = ImageDraw.Draw(cut)
    dc.rounded_rectangle([cx - 260, 793, cx + 260, 801], radius=4, fill=255)
    dc.rounded_rectangle([cx - 146, 496, cx + 146, 504], radius=4, fill=255)
    dc.rounded_rectangle([cx - 146, 452, cx + 146, 460], radius=4, fill=255)
    return ImageChops.subtract(m, cut)


def crown_mask():
    """A three-pointed crown, set at a jaunty tilt on the pawn's head."""
    m = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(m)
    cx, base = 512, 250
    w = 250
    # the band
    d.rounded_rectangle([cx - w / 2, base - 8, cx + w / 2, base + 40], radius=10, fill=255)
    # the points
    pts = [(cx - w / 2, base), (cx - w / 2 - 6, base - 104), (cx - w / 4, base - 34),
           (cx, base - 136), (cx + w / 4, base - 34), (cx + w / 2 + 6, base - 104),
           (cx + w / 2, base)]
    d.polygon(pts, fill=255)
    for (x, y, r) in [(cx - w / 2 - 6, base - 110, 20), (cx, base - 144, 23), (cx + w / 2 + 6, base - 110, 20)]:
        d.ellipse([x - r, y - r, x + r, y + r], fill=255)
    # jewels on the band, cut out so the tile shows through as settings
    for x in (cx - 62, cx, cx + 62):
        d.ellipse([x - 11, base + 5, x + 11, base + 27], fill=0)
    return m.rotate(-16, resample=Image.BICUBIC, center=(cx, base + 30), translate=(18, -10))


def draw(size):
    radius = 210
    tile = Image.new("L", (S, S), 0)
    ImageDraw.Draw(tile).rounded_rectangle([0, 0, S - 1, S - 1], radius=radius, fill=255)
    rim = 22
    inner = Image.new("L", (S, S), 0)
    ImageDraw.Draw(inner).rounded_rectangle([rim, rim, S - 1 - rim, S - 1 - rim], radius=radius - rim, fill=255)

    gold = vertical(GOLD_TOP, GOLD_MID, GOLD_LOW, 200, 880)
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    im.paste(vertical(GOLD_TOP, GOLD_MID, GOLD_LOW), (0, 0), tile)   # the rim
    im.paste(radial_tile(), (0, 0), inner)

    sq, sq_mask = board(inner)
    im.paste(sq, (0, 0), sq_mask)

    pawn = pawn_mask()
    crown = crown_mask()
    # the crown stands in front of the head: cut a dark gap round it
    gap = crown.filter(ImageFilter.MaxFilter(17))
    pawn = ImageChops.subtract(pawn, gap)

    piece = ImageChops.lighter(pawn, crown)
    shadow = piece.filter(ImageFilter.GaussianBlur(22)).point(lambda v: v * 0.6)
    shadow = ImageChops.offset(shadow, 10, 18)
    im.paste((0, 0, 0), (0, 0), ImageChops.multiply(shadow, inner))
    # the pawn's cast shadow on the board
    foot = Image.new("L", (S, S), 0)
    ImageDraw.Draw(foot).ellipse([512 - 280, 830, 512 + 300, 900], fill=200)
    foot = foot.filter(ImageFilter.GaussianBlur(24))
    im.paste((0, 0, 0), (0, 0), ImageChops.multiply(foot, inner))

    im.paste(gold, (0, 0), pawn)
    im.paste(vertical(CROWN_TOP, (240, 200, 98), CROWN_LOW, 100, 300), (0, 0), crown)

    # the promotion's glint: one four-point star off the crown's tip
    star = Image.new("L", (S, S), 0)
    ds = ImageDraw.Draw(star)
    sx, sy, r1, r2 = 790, 168, 58, 11
    pts = []
    for k in range(8):
        a = math.pi / 4 * k - math.pi / 2
        r = r1 if k % 2 == 0 else r2
        pts.append((sx + r * math.cos(a), sy + r * math.sin(a)))
    ds.polygon(pts, fill=255)
    ds.ellipse([sx - 14, sy - 14, sx + 14, sy + 14], fill=255)
    glow = star.filter(ImageFilter.GaussianBlur(10)).point(lambda v: v * 0.5)
    im.paste((255, 236, 170), (0, 0), ImageChops.multiply(glow, inner))
    im.paste(CROWN_TOP, (0, 0), ImageChops.multiply(star, inner))

    # light on the turned wood: a soft highlight down the left of the head
    # and body, kept inside the piece
    hi = Image.new("L", (S, S), 0)
    dh = ImageDraw.Draw(hi)
    dh.ellipse([440, 300, 492, 400], fill=150)
    dh.polygon([(470, 520), (488, 520), (452, 740), (418, 740)], fill=90)
    hi = ImageChops.multiply(hi.filter(ImageFilter.GaussianBlur(14)), pawn)
    im.paste((255, 248, 222), (0, 0), hi)
    return im.resize((size, size), Image.LANCZOS)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    draw(256).save(OUT / "store-icon.png")
    for name, size in (("p4wnp1_panel.png", 100), ("p4wnp1_panel_100.png", 100),
                       ("p4wnp1_panel_80.png", 80)):
        draw(size).save(OUT / name)
    print("icons written to", OUT)


if __name__ == "__main__":
    main()
