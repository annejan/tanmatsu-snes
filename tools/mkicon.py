#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Draws the app's icons: four coloured buttons in a diamond on a light grey
# rounded tile, with a dark cross on the left, as on a game pad.
# Run from the repository root: tools/mkicon.py
from PIL import Image, ImageDraw


def icon(size, scale=8):
    n = size * scale
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([0, n * 0.14, n - 1, n * 0.86], radius=n * 0.30, fill=(0xC8, 0xC8, 0xD0, 255),
                        outline=(0x70, 0x70, 0x80, 255), width=max(1, n // 40))
    # the cross
    cx, cy, a, b = n * 0.27, n * 0.50, n * 0.15, n * 0.05
    d.rectangle([cx - a, cy - b, cx + a, cy + b], fill=(0x30, 0x30, 0x38, 255))
    d.rectangle([cx - b, cy - a, cx + b, cy + a], fill=(0x30, 0x30, 0x38, 255))
    # the buttons: top, right, bottom, left
    bx, by, o, r = n * 0.73, n * 0.50, n * 0.12, n * 0.075
    colours = [(0x30, 0x60, 0xD0), (0xD0, 0x30, 0x30), (0xE0, 0xC0, 0x20), (0x30, 0xA0, 0x40)]
    for (dx, dy), c in zip([(0, -1), (1, 0), (0, 1), (-1, 0)], colours):
        x, y = bx + dx * o, by + dy * o
        d.ellipse([x - r, y - r, x + r, y + r], fill=c + (255,))
    return img.resize((size, size), Image.LANCZOS)


for s in (16, 32, 64):
    icon(s).save(f"metadata/icon{s}.png")
