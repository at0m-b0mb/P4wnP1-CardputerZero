#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 at0m-b0mb
# SPDX-License-Identifier: GPL-3.0-only
"""
Generate images/flow.png (light) and images/flow-dark.png (dark).

The "Where the keys take you" diagram for the README, with every screen's
actual key bindings drawn from app/src/app/app.cpp.

Key corrections over the hand-drawn original:
  Payloads:  X → S   (stop everything running)
  Loadouts:  X → Del (delete, after a confirm)
  Jobs:      X → S   (stop everything running)
             added Up Dn / Enter / Del for stored TAS sets
"""

import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "images")

# ── Fonts (macOS system) ─────────────────────────────────────────────────────
SERIF = "/System/Library/Fonts/Supplemental/Didot.ttc"
SANS = "/System/Library/Fonts/Avenir Next.ttc"
MONO = "/System/Library/Fonts/Supplemental/Andale Mono.ttf"

def _font(path, size, index=0):
    try:
        return ImageFont.truetype(path, size, index=index)
    except Exception:
        return ImageFont.load_default()

# ── Palette ──────────────────────────────────────────────────────────────────
THEMES = {
    "light": {
        "bg":       (0xF3, 0xF1, 0xEC),
        "card":     (0xFF, 0xFF, 0xFF),
        "border":   (0xD9, 0xD3, 0xC7),
        "ink":      (0x1A, 0x17, 0x13),
        "ink2":     (0x5C, 0x56, 0x4B),
        "brass":    (0x80, 0x63, 0x1D),
        "gold_bg":  (0xB0, 0x8D, 0x37),
        "confirm_border": (0xB0, 0x8D, 0x37),
        "arrow":    (0x80, 0x63, 0x1D),
    },
    "dark": {
        "bg":       (0x0E, 0x0E, 0x0E),
        "card":     (0x1A, 0x1A, 0x1A),
        "border":   (0x2A, 0x2A, 0x2A),
        "ink":      (0xED, 0xE8, 0xE0),
        "ink2":     (0xC2, 0xBB, 0xB1),
        "brass":    (0xC2, 0x9D, 0x3A),
        "gold_bg":  (0xB0, 0x8D, 0x37),
        "confirm_border": (0xB0, 0x8D, 0x37),
        "arrow":    (0xC2, 0x9D, 0x3A),
    },
}

# ── Layout ───────────────────────────────────────────────────────────────────
W, H = 2800, 1560
CARD_W, CARD_H = 580, 300
GAP_X = 80
GAP_Y = 100
ROW1_Y = 120
ROW2_Y = ROW1_Y + CARD_H + GAP_Y
LEFT_X = 60

# Title font size
TITLE_SIZE = 60
SCREEN_NAME_SIZE = 36
SUBTITLE_SIZE = 22
BODY_SIZE = 24
KEY_SIZE = 24
FOOTER_SIZE = 22
SMALL_SIZE = 20

# ── Screen data (from app.cpp) ──────────────────────────────────────────────
SCREENS_ROW1 = [
    {
        "name": "Status",
        "sub": "READ ONLY",
        "body": ["Nothing here changes the device.",
                 "Re-reads every 5s, and says",
                 "how old the figures are."],
        "keys": [],
    },
    {
        "name": "Cable",
        "sub": "COMPOSE USB",
        "body": [],
        "keys": [
            ("Up Dn", "move between functions"),
            ("Lf Rt", "jump column"),
            ("Space", "toggle one on or off"),
            ("Enter", "deploy, after a confirm"),
        ],
    },
    {
        "name": "Payloads",
        "sub": "RUN HID SCRIPTS",
        "body": [],
        "keys": [
            ("Up Dn", "move between payloads"),
            ("Enter", "run, after a confirm"),
            ("S", "stop everything running"),
        ],
    },
    {
        "name": "Loadouts",
        "sub": "STORED BUNDLES",
        "body": [],
        "keys": [
            ("Up Dn", "move between loadouts"),
            ("Enter", "apply, after a confirm"),
            ("B", "apply it at every boot"),
            ("Del", "delete, after a confirm"),
        ],
    },
]

SCREENS_ROW2 = [
    {
        "name": "Jobs",
        "sub": "WHAT IS RUNNING",
        "body": ["Re-reads every 2s, because",
                 "jobs end by themselves."],
        "keys": [
            ("S", "stop everything running"),
        ],
    },
    {
        "name": "System",
        "sub": "THE DEVICE ITSELF",
        "body": [],
        "keys": [
            ("Up Dn", "move between actions"),
            ("Enter", "do it, after a confirm"),
        ],
        "extra": ["Three toggles: auto-start,",
                   "hotspot, boot default."],
    },
    {
        "name": "Network",
        "sub": "WI-FI TEMPLATES",
        "body": [],
        "keys": [
            ("Up Dn", "move between templates"),
            ("Enter", "deploy, after a confirm"),
            ("Del", "delete, after a confirm"),
            ("E", "toggle Wi-Fi / Ethernet"),
        ],
    },
    {
        "name": "Bluetooth",
        "sub": "BT STACK STATE",
        "body": ["What the Bluetooth stack",
                 "reports. Scan results",
                 "update live."],
        "keys": [],
    },
]

# ── Confirm flow ─────────────────────────────────────────────────────────────
CONFIRM_BOXES = [
    ("Selected", "nothing has happened yet"),
    ("Confirm", "the consequence is named"),
    ("Running", "the panel is blocked"),
    ("Result", "in the service's own words"),
]


def draw_flow(theme_name):
    t = THEMES[theme_name]
    img = Image.new("RGB", (W, H), t["bg"])
    d = ImageDraw.Draw(img)

    f_title = _font(SERIF, TITLE_SIZE)
    f_name = _font(SANS, SCREEN_NAME_SIZE, index=8)   # Avenir Next Bold
    f_sub = _font(MONO, SUBTITLE_SIZE)
    f_body = _font(SANS, BODY_SIZE, index=0)           # Avenir Next Regular
    f_key = _font(MONO, KEY_SIZE)
    f_footer = _font(SANS, FOOTER_SIZE, index=8)       # Bold
    f_small = _font(SANS, SMALL_SIZE, index=0)
    f_tab = _font(MONO, 22)

    # Title
    d.text((LEFT_X, 30), "Where the keys take you", fill=t["ink"], font=f_title)
    # Title rule
    d.line([(LEFT_X, 95), (W - LEFT_X, 95)], fill=t["border"], width=2)

    def draw_card(x, y, screen):
        # Card background and border
        d.rounded_rectangle(
            [x, y, x + CARD_W, y + CARD_H],
            radius=12, fill=t["card"], outline=t["border"], width=2,
        )
        # Screen name
        cx, cy = x + 20, y + 18
        d.text((cx, cy), screen["name"], fill=t["ink"], font=f_name)
        cy += 42
        # Subtitle in brass mono
        d.text((cx, cy), screen["sub"], fill=t["brass"], font=f_sub)
        cy += 36

        # Body text (if any)
        for line in screen.get("body", []):
            d.text((cx, cy), line, fill=t["ink2"], font=f_body)
            cy += 30

        # Key bindings
        for key_label, desc in screen.get("keys", []):
            d.text((cx, cy), key_label, fill=t["brass"], font=f_key)
            d.text((cx + 110, cy), desc, fill=t["ink2"], font=f_body)
            cy += 30

        # Extra text (like System's toggles note)
        for line in screen.get("extra", []):
            d.text((cx, cy), line, fill=t["ink2"], font=f_body)
            cy += 30

    def draw_tab_arrow(x1, y1, x2, y2):
        """Draw a Tab arrow between two cards."""
        mid_x = (x1 + x2) // 2
        # Arrow line
        d.line([(x1, y1), (x2 - 12, y2)], fill=t["arrow"], width=2)
        # Arrowhead
        ax, ay = x2 - 12, y2
        d.polygon([(ax, ay - 6), (ax + 12, ay), (ax, ay + 6)], fill=t["arrow"])
        # "Tab" label above
        d.text((mid_x - 16, y1 - 24), "Tab", fill=t["brass"], font=f_tab)

    # Row 1
    for i, scr in enumerate(SCREENS_ROW1):
        x = LEFT_X + i * (CARD_W + GAP_X)
        draw_card(x, ROW1_Y, scr)
        if i < len(SCREENS_ROW1) - 1:
            ax = x + CARD_W + 8
            ay = ROW1_Y + CARD_H // 2
            bx = ax + GAP_X - 16
            draw_tab_arrow(ax, ay, bx, ay)

    # Row 2
    for i, scr in enumerate(SCREENS_ROW2):
        x = LEFT_X + i * (CARD_W + GAP_X)
        draw_card(x, ROW2_Y, scr)
        if i < len(SCREENS_ROW2) - 1:
            ax = x + CARD_W + 8
            ay = ROW2_Y + CARD_H // 2
            bx = ax + GAP_X - 16
            draw_tab_arrow(ax, ay, bx, ay)

    # Tab-wraps note
    wrap_y = ROW2_Y + CARD_H + 30
    d.text((LEFT_X, wrap_y),
           "Tab wraps: Loadouts to Jobs, and Bluetooth back to Status.",
           fill=t["ink2"], font=f_small)

    # ── Confirm flow section ─────────────────────────────────────────────
    confirm_y = wrap_y + 55
    d.text((LEFT_X, confirm_y),
           "Every action that changes the device uses this shape",
           fill=t["ink"], font=f_footer)
    confirm_y += 50

    box_w, box_h = 280, 80
    box_gap = 55
    box_x = LEFT_X + 20
    for i, (label, sub) in enumerate(CONFIRM_BOXES):
        bx = box_x + i * (box_w + box_gap)
        outline = t["confirm_border"] if label == "Confirm" else t["border"]
        lw = 3 if label == "Confirm" else 2
        d.rounded_rectangle(
            [bx, confirm_y, bx + box_w, confirm_y + box_h],
            radius=10, fill=t["card"], outline=outline, width=lw,
        )
        d.text((bx + 16, confirm_y + 12), label, fill=t["ink"], font=f_name)
        d.text((bx + 16, confirm_y + 50), sub, fill=t["ink2"], font=f_small)
        # Arrow to next box
        if i < len(CONFIRM_BOXES) - 1:
            ax = bx + box_w + 8
            ay = confirm_y + box_h // 2
            ex = ax + box_gap - 16
            d.line([(ax, ay), (ex, ay)], fill=t["arrow"], width=2)
            d.polygon([(ex, ay - 5), (ex + 10, ay), (ex, ay + 5)], fill=t["arrow"])

    # Key labels under the confirm flow
    key_y = confirm_y + box_h + 15
    # Enter between Selected and Confirm
    enter_x = box_x + box_w // 2
    d.line([(enter_x, key_y), (enter_x, key_y + 20)], fill=t["arrow"], width=2)
    d.line([(enter_x, key_y + 20), (enter_x + box_w // 2 + box_gap // 2, key_y + 20)],
           fill=t["arrow"], width=2)
    d.text((enter_x + 20, key_y + 24), "Enter", fill=t["brass"], font=f_tab)
    # N or Esc below the bracket
    d.text((enter_x + 20, key_y + 50), "N or Esc", fill=t["ink2"], font=f_small)
    # Y between Confirm and Running
    y_x = box_x + box_w + box_gap + box_w + 10
    d.text((y_x, key_y + 24), "Y", fill=t["brass"], font=f_tab)

    # Footer notes
    foot_y = key_y + 85
    d.text((LEFT_X, foot_y),
           "Esc dismisses a confirm or a result first. Only on an idle screen does it mean go back.",
           fill=t["ink"], font=f_footer)
    foot_y += 28
    d.text((LEFT_X, foot_y),
           "Deploying re-enumerates USB. A payload types into the attached host. "
           "A loadout changes both at once. Each says so first.",
           fill=t["ink2"], font=f_small)

    return img


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for name, suffix in [("light", "flow.png"), ("dark", "flow-dark.png")]:
        img = draw_flow(name)
        path = os.path.join(OUT, suffix)
        img.save(path, optimize=True)
        print(f"  {path}  ({img.size[0]}x{img.size[1]})")
