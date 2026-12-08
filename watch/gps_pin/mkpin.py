#!/usr/bin/env python3
"""Draws the GPS pin: a plain green map pin, no outline, transparent background and a transparent hole (alpha).
Green = the stock GPS "fix" green, sampled from /nand/system/image/sport_other.res id 3050 (RGB 110,207,15, the most frequent opaque colour that is not black).

    python3 -I watch/gps_pin/mkpin.py [outdir]

Writes the original probe's pin24.png/bin (TRUE_COLOR_ALPHA, 1728 bytes) and
the firmware's enlarged pin31.png/bin (INDEXED_4BIT, 560 bytes).
Needs numpy and Pillow (the dev container has them). Deterministic."""
import math, os, struct, sys
import numpy as np
from PIL import Image, ImageDraw

N, SS = 24, 8
GREEN = (110, 207, 15)
HERE = os.path.dirname(os.path.abspath(__file__))


def pin_alpha(size=N):
    cx, cy, R, tipy = 12.0, 8.6, 7.0, 22.0
    scale = size / N
    cx, cy, R, tipy = (v * scale for v in (cx, cy, R, tipy))
    im = Image.new("L", (size * SS, size * SS), 0); d = ImageDraw.Draw(im)
    d.ellipse([(cx - R) * SS, (cy - R) * SS, (cx + R) * SS, (cy + R) * SS], fill=255)
    a = math.acos(R / (tipy - cy))                                   # tangent points seen from the tip
    d.polygon([((cx - R * math.sin(a)) * SS, (cy + R * math.cos(a)) * SS), ((cx + R * math.sin(a)) * SS, (cy + R * math.cos(a)) * SS), (cx * SS, tipy * SS)], fill=255)
    hole = 2.6 * scale
    d.ellipse([(cx - hole) * SS, (cy - hole) * SS, (cx + hole) * SS, (cy + hole) * SS], fill=0)    # hole: transparent
    return np.asarray(im.resize((size, size), Image.BOX), float) / 255


def build_firmware():
    """31px (~30% larger) cf9 INDEXED_4BIT: BGRA palette, high nibble first.

    Sixteen alpha levels keep the soft edge while fitting below ARM_FLAG_FLASH.
    Each odd-width row has a zero low padding nibble, as LVGL requires.
    The original 24px probe image is kept byte-identical by build().
    """
    size = 31
    indices = np.rint(pin_alpha(size) * 15).astype(np.uint8)
    rgba = np.zeros((size, size, 4), np.uint8)
    rgba[..., :3] = GREEN; rgba[..., 3] = indices * 17
    rgba[indices == 0, :3] = 0
    raw = bytearray(64 + size * ((size + 1) // 2))
    for i in range(1, 16):
        raw[i * 4:i * 4 + 4] = bytes((*reversed(GREEN), i * 17))
    for y in range(size):
        for x in range(size):
            raw[64 + y * ((size + 1) // 2) + x // 2] |= int(indices[y, x]) << (4 if x % 2 == 0 else 0)
    return rgba, bytes(raw)


def build():
    a = (pin_alpha() * 255).round().astype(np.uint8)
    rgba = np.zeros((N, N, 4), np.uint8); rgba[..., :3] = GREEN; rgba[..., 3] = a
    rgba[a == 0, :3] = 0
    raw = bytearray()
    for r in range(N):
        for c in range(N):
            R, G, B, A = (int(v) for v in rgba[r, c]); raw += struct.pack("<HB", ((R >> 3) << 11) | ((G >> 2) << 5) | (B >> 3), A)
    return rgba, bytes(raw)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else HERE
    rgba, raw = build()
    Image.fromarray(rgba, "RGBA").save(os.path.join(out, "pin24.png")); open(os.path.join(out, "pin24.bin"), "wb").write(raw)
    print("pin24.bin", len(raw), "bytes")
    rgba, raw = build_firmware()
    Image.fromarray(rgba, "RGBA").save(os.path.join(out, "pin31.png")); open(os.path.join(out, "pin31.bin"), "wb").write(raw)
    print("pin31.bin", len(raw), "bytes (indexed4)")
