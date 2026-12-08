#!/usr/bin/env python3
"""Create illustrative Photo catalog images from a photo and captured app controls.

Photo: Nathan Anderson, https://unsplash.com/photos/SDCPcgB0B5I (Unsplash License).
The HUD is copied from the firmware emulator capture; the image is composited because
its JPEG decoder is not emulated correctly. This is an illustration, not a capture.
"""
from io import BytesIO
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
source = Image.open(ROOT / 'docs/catalog/source/photo-nathan-anderson.jpg').convert('RGB')
# Use a portrait crop as a phone's portrait photo, then the normal-size fit and
# quality 75 JPEG used by PhotoFrame. Simulate the band's RGB565 output.
w, h = source.size
crop_w = round(h * 3 / 4)
source = source.crop(((w-crop_w)//2, 0, (w-crop_w)//2 + crop_w, h))
source = source.resize((256, 341), Image.Resampling.BILINEAR)
buf = BytesIO(); source.save(buf, 'JPEG', quality=75); buf.seek(0)
source = Image.open(buf).convert('RGB')
source = source.quantize(colors=256, method=Image.Quantize.MEDIANCUT).convert('RGB')
source = source.point([v & 248 for v in range(256)] * 3)
out = ROOT / 'docs/catalog/img/band/photo'
frame = Image.new('RGB', (256, 402)); frame.paste(source, (0, 30))
# The capture's final 4x position is clamped to the top-right corner.
zoom = source.crop((192, 0, 256, 101)).resize((256, 404), Image.Resampling.NEAREST).crop((0, 0, 256, 402))
hud = Image.open(ROOT / 'docs/catalog/source/photo-hud-capture.png').convert('RGB')
mask = Image.new('L', (256, 402)); draw = ImageDraw.Draw(mask)
for box, radius in [((8, 8, 83, 51), 22), ((90, 8, 165, 51), 22), ((172, 8, 247, 51), 22),
                    ((8, 72, 83, 115), 22), ((172, 72, 247, 115), 22),
                    ((24, 340, 71, 387), 24), ((184, 340, 231, 387), 24),
                    ((96, 332, 159, 395), 32)]:
    draw.rounded_rectangle(box, radius=radius, fill=255)
frame.paste(hud, (0, 0), mask); frame.save(out / '04-shown.png', optimize=True)
zoom.paste(hud, (0, 0), mask); zoom.save(out / '05-zoom.png', optimize=True)

# These captures were made after loading a synthetic test photo. Present their
# status overlays on black so decoder artifacts do not masquerade as a photo.
for name in ('02-opening-camera', '03-countdown', '06-no-answer', '07-no-photo-error'):
    capture = Image.open(ROOT / 'docs/catalog/source' / ('photo-' + name + '.png')).convert('RGB')
    clean = Image.new('RGB', capture.size, 'black')
    mask = Image.new('L', capture.size)
    draw = ImageDraw.Draw(mask)
    for box, radius in [((8, 8, 83, 51), 22), ((90, 8, 165, 51), 22), ((172, 8, 247, 51), 22),
                        ((8, 72, 83, 115), 22), ((172, 72, 247, 115), 22),
                        ((24, 340, 71, 387), 24), ((184, 340, 231, 387), 24),
                        ((96, 332, 159, 395), 32)]:
        draw.rounded_rectangle(box, radius=radius, fill=255)
    if name != '03-countdown':
        draw.rounded_rectangle((16, 200, 239, 265), radius=15, fill=255)
    # Controls are grayscale; remove colored decoder bleed on their antialiased edges.
    clean.paste(capture.convert('L').convert('RGB'), (0, 0), mask)
    if name == '03-countdown':
        # Copy the white countdown glyph without the broken JPEG behind it.
        for y in range(85, 125):
            for x in range(100, 156):
                pixel = capture.getpixel((x, y))
                if min(pixel) >= 180 and max(pixel) - min(pixel) <= 25:
                    clean.putpixel((x, y), pixel)
    clean.save(out / (name + '.png'), optimize=True)
