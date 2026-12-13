#!/usr/bin/env python3
"""The companion icons must match the band's packed, quantized pixels."""
from pathlib import Path
import re
from PIL import Image

root = Path(__file__).resolve().parents[2]
header = (root / 'watch/home_icons.h').read_text()
arrays = re.findall(r'    \{\s*([^{}]*?)\s*\},', header, re.S)
assert len(arrays) == 15
for i, array in enumerate(arrays):
    data = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', array))
    assert len(data) == 64 + 72 * 48 // 2
    colors = [(data[4*n+2], data[4*n+1], data[4*n], data[4*n+3]) for n in range(16)]
    expected = [colors[n] for pair in data[64:] for n in (pair >> 4, pair & 15)]
    with Image.open(root / f'android/app/src/main/assets/band-visuals/scene_{i}.png') as icon:
        assert icon.size == (72, 48)
        assert list(icon.convert('RGBA').getdata()) == expected, f'scene_{i}.png differs from the band'
print('Home controls icons match the band')
