#!/usr/bin/env python3
"""Render initial-state illustrations of the pinned toolkit's four catalog apps.

These are source-layout drawings, not emulator or firmware screenshots. Coordinates,
RGB565 colours and initial values follow src/watch/apps/{counter,dice,tennis,mars}.c
and src/watch/ui.h at c9ecea8a3278553c3e768d648dc090fc4725de4f. DejaVu Sans
substitutes for the firmware font. No private firmware or device is required.
"""
from pathlib import Path
import argparse
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
PALETTE = dict(black=0x0000, white=0xffff, card=0x2124, btn=0x5ade,
               muted=0xadd8, line=0x4a49, serve=0xff2a, a=0x7e5f, b=0xfd4d)


def rgb(n):
    return ((n >> 11 & 31) * 255 // 31, (n >> 5 & 63) * 255 // 63, (n & 31) * 255 // 31)


class Screen:
    def __init__(self):
        self.image = Image.new('RGB', (256, 402))
        self.draw = ImageDraw.Draw(self.image)

    def box(self, x, y, w, h, r, color='card'):
        self.draw.rounded_rectangle((x, y, x+w-1, y+h-1), radius=r,
                                    fill=rgb(PALETTE.get(color, color)))

    def text(self, x, y, w, value, size=24, color='white', centered=True):
        font = ImageFont.truetype(FONT, size)
        while self.draw.textlength(value, font=font) > w and size > 8:
            size -= 1
            font = ImageFont.truetype(FONT, size)
        offset = (w-self.draw.textlength(value, font=font))/2 if centered else 0
        # LVGL labels use a line box; Pillow's ascender offset is removed here.
        self.draw.text((x+offset, y-font.getbbox('Ag')[1]), value, font=font,
                       fill=rgb(PALETTE.get(color, color)))

    def pill(self, x, label, w=118, enabled=True):
        self.box(x, 344, w, 52, 26, 'btn' if enabled else 'card')
        self.text(x, 357, w, label, 28)


def render(out):
    out.mkdir(parents=True, exist_ok=True)
    s = Screen()
    s.text(0, 8, 256, 'Counter', color='muted')
    s.box(1, 42, 254, 290, 26)
    s.text(1, 122, 254, '0', 86)
    s.text(1, 280, 254, 'Tap to add', color='muted')
    s.pill(6, '-1', enabled=False); s.pill(132, 'Reset')
    s.image.save(out / 'detail_counter.png', optimize=True)

    s = Screen()
    s.text(0, 8, 256, 'Dice', color='muted')
    s.box(44, 80, 168, 168, 26, 'white')
    # Initial die is six, with the source's D/6 dots and D*11/40 offsets.
    for col in (-1, 1):
        for row in (-1, 0, 1):
            s.box(44+70+col*46, 80+70+row*46, 28, 28, 14, 'black')
    s.pill(6, 'Roll'); s.pill(132, '1 die')
    s.image.save(out / 'detail_dice.png', optimize=True)

    s = Screen()
    for i, player in enumerate(('A', 'B')):
        y = 42+i*136
        s.box(1, y, 254, 130, 26)
        s.text(15, y+12, 40, player, 32, 'a' if i == 0 else 'b')
        if i == 0:
            s.box(26, y+92, 14, 14, 7, 'serve')
        s.text(63, y+40, 96, '0', 36, centered=False)
        s.box(161, y+19, 2, 92, 0, 'line')
        s.text(165, y+36, 90, '0', 44)
    s.pill(6, 'Undo', enabled=False); s.pill(132, 'Stats')
    s.image.save(out / 'detail_tennis.png', optimize=True)

    s = Screen()
    names = ('Credits', 'Steel', 'Titanium', 'Plants', 'Energy', 'Heat')
    colors = (0xfe45, 0xb367, 0x9515, 0x564b, 0xab3b, 0xf2c6)
    for i, (label, color) in enumerate(zip(names, colors)):
        y = 4+i*56
        s.box(1, y, 254, 52, 26)
        s.text(13, y+11, 104, label, color=color, centered=False)
        for x, sign, enabled in ((117, '-', i == 0), (201, '+', True)):
            s.box(x, y+5, 42, 42, 21, 'btn' if enabled else 'card')
            s.text(x, y+13, 42, sign, 28)
        s.text(159, y+15, 40, '0', 32)
    s.pill(6, 'Reset', w=244)
    s.image.save(out / 'detail_mars.png', optimize=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT / 'android/app/src/main/assets/band-visuals')
    render(parser.parse_args().out)
