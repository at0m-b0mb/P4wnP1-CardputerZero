#!/usr/bin/env python3
"""Tile a run's frames into one labelled contact sheet: sheet.py <dir> [cols]"""
import os
import sys

from PIL import Image, ImageDraw

d = sys.argv[1]
cols = int(sys.argv[2]) if len(sys.argv) > 2 else 3
names = sorted(n for n in os.listdir(d) if n.endswith(".png") and n != "sheet.png")
W, H, LABEL, SCALE = 320, 170, 14, 2
cw, ch = W * SCALE, H * SCALE + LABEL
rows = (len(names) + cols - 1) // cols
sheet = Image.new("RGB", (cols * cw, rows * ch), (40, 40, 40))
draw = ImageDraw.Draw(sheet)
for i, n in enumerate(names):
    x, y = (i % cols) * cw, (i // cols) * ch
    img = Image.open(os.path.join(d, n)).resize((W * SCALE, H * SCALE), Image.NEAREST)
    sheet.paste(img, (x, y + LABEL))
    draw.text((x + 4, y + 1), n[:-4], fill=(255, 210, 90))
sheet.save(os.path.join(d, "sheet.png"))
print(os.path.join(d, "sheet.png"))
