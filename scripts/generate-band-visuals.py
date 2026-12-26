#!/usr/bin/env python3
"""Regenerate native visual assets from the approved prototype sources."""
from pathlib import Path
from PIL import Image
import runpy

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'android/app/src/main/assets/band-visuals'
APPS = ('home_controls', 'map_app', 'todo', 'shortcuts', 'sets_timer', 'level', 'counter', 'dice', 'tennis', 'mars',
        'photo_app', 'music_app', 'space_probe', 'whatsapp_viewer', 'kbd_app', 'reader_app')
PREVIEWS = {
    'tile_home_controls': 'docs/ui-prototype/captures/home-tile-source.png',
    'tile_todo': 'docs/ui-prototype/captures/todo-tile-source.png',
    'tile_shortcuts': 'docs/ui-prototype/captures/shortcuts-tile-source.png',
    'tile_sets_timer': 'docs/ui-prototype/captures/sets-tile-source.png',
    'tile_level': 'docs/ui-prototype/captures/level-tile-source.png',
    'detail_home_controls': 'docs/ui-prototype/captures/home-detail-source.png',
    'detail_todo': 'docs/ui-prototype/captures/todo-detail-source.png',
    'detail_shortcuts': 'docs/ui-prototype/captures/shortcuts-hub-source.png',
    'detail_map_app': 'docs/catalog/img/band/map/01-overview.png',
    'detail_sets_timer': 'docs/catalog/img/band/sets-timer/01-setup.png',
    'detail_level': 'docs/catalog/img/band/level/01-live.png',
    # Photo, Music and Space probe use their catalog screens; a hosted tile uses the same full-screen picture.
    'detail_photo_app': 'docs/catalog/img/band/photo/04-shown.png',
    'detail_music_app': 'docs/catalog/img/band/music/01-now-playing.png',
    'detail_space_probe': 'docs/catalog/img/band/space-probe/01-storage.png',
    'detail_whatsapp_viewer': 'docs/catalog/img/band/whatsapp-viewer/01-list.png',
    'detail_kbd_app': 'docs/catalog/img/band/keyboard/01-qwerty.png',
    'detail_reader_app': 'docs/catalog/img/band/reader/02-home.png',
}


def save(source, destination, transparent=False):
    with Image.open(ROOT / source) as image:
        image = image.convert('RGBA')
        (clear_background(image) if transparent else image).save(OUT / (destination + '.png'), optimize=True)


def clear_background(image, tolerance=16):
    """Make the band button's flat dark backdrop transparent: a flood fill from the border over pixels close to the corner colour.
    Pixels next to the cleared area that are only partly backdrop get a matching partial alpha, so edges stay smooth."""
    w, h = image.size
    px = image.load()
    base = px[0, 0][:3]
    def distance(p):
        return max(abs(p[0] - base[0]), abs(p[1] - base[1]), abs(p[2] - base[2]))
    seen = set()
    stack = [(x, y) for x in range(w) for y in (0, h - 1)] + [(x, y) for y in range(h) for x in (0, w - 1)]
    while stack:
        x, y = stack.pop()
        if (x, y) in seen or not (0 <= x < w and 0 <= y < h) or distance(px[x, y]) > tolerance:
            continue
        seen.add((x, y))
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    out = image.copy()
    o = out.load()
    for x, y in seen:
        o[x, y] = (0, 0, 0, 0)
    # Anti-aliased rim: un-blend the backdrop from pixels touching the cleared area.
    for x in range(w):
        for y in range(h):
            if (x, y) in seen:
                continue
            if any((x + dx, y + dy) in seen for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                r, g, b, a = px[x, y]
                bright = max(r, g, b); back = max(base)
                alpha = min(1.0, max(0.0, (bright - back) / max(1, 255 - back))) if bright < 200 else 1.0
                if alpha < 1.0:
                    k = max(alpha, 1e-3)
                    o[x, y] = tuple(min(255, max(0, int((c - base[i] * (1 - k)) / k))) for i, c in enumerate((r, g, b))) + (int(255 * alpha),)
    return out


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for name in APPS:
        data = (ROOT / 'build/f3x-stage' / (name + '.f3x')).read_bytes()
        if data[:4] != b'F3X1' or len(data) < 64 + 2112:
            raise ValueError(f'Invalid F3X icon: {name}')
        data = data[64:64 + 2112]
        palette = [(data[i + 2], data[i + 1], data[i], data[i + 3]) for i in range(0, 64, 4)]
        image = Image.new('RGBA', (64, 64))
        image.putdata([palette[(data[64 + i // 2] >> (4 if i % 2 == 0 else 0)) & 15] for i in range(4096)])
        image.save(OUT / ('icon_' + name + '.png'), optimize=True)
    # Home control scene artwork is generated alongside the band icons by
    # watch/generate_home_icons.py; don't replace it with unquantized crops.
    for name, source in PREVIEWS.items():
        save(source, name)
    runpy.run_path(str(ROOT / 'scripts/render-catalog-previews.py'))['render'](OUT)


if __name__ == '__main__':
    main()
