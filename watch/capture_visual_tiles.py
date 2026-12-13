#!/usr/bin/env python3
"""Capture current hosted tile layouts without relying on app-specific interaction tests.

Run CAPTURE_SCRIPT=watch/capture_visual_tiles.py scripts/capture-watch --source-preview.
Uses the same firmware tile setup and source-object renderer as capture_tile.py.
"""
from pathlib import Path

src = Path(__file__).with_name('capture_tile.py').read_text()
# Reuse the production tile framework setup and lifecycle helpers, not the
# interaction assertions, which intentionally test specific historical flows.
exec(compile(src.split('# ---- 1. stock creation order:')[0], 'capture_tile.py', 'exec'))

s.virtual['/user/hub/a01.f3x'] = (ROOT / 'build/watch/sets_timer.f3x').read_bytes()
s.virtual['/user/hub/a02.f3x'] = (ROOT / 'build/watch/level.f3x').read_bytes()
body = b'TIL1' + bytes([0, 6, 2, 1, 255])
s.virtual['/user/tiles.cfg'] = body + struct.pack('<I', zlib.crc32(body))
for tile, name in [(TILE_ID, 'home'), (TODO_ID, 'todo'), (STRESS_ID, 'level'), (STEPS_ID, 'sets')]:
    e.write(STATE, bytes([0xff] * 0x30)); e.write(STATE, bytes([tile])); e.write(STATE + 0x2d, b'\x01')
    if name == 'sets':
        # The resident timer validates band PSRAM addresses. Model the same
        # allocator and thread creation used by capture_sets.py so the normal
        # setup is shown instead of an emulator-only "No background" error.
        from emu_heap import Heap
        e.uc.mem_map(0x3c000000, 0x200000)
        h = Heap('app', 0x3c000000, 0x3c200000, write=e.write, read=e.read,
                 fill=0, align=16, on_error=s.lvgl_options['errors'])
        e.hook(0x2c0eb00c, lambda em: h.alloc(em.arg(0)))
        e.hook(0x2c0eb018, lambda em: h.free(em.arg(0)) or 0)
        e.hook(0x2c2bde08, lambda em: 1)
    scr = stock_create()
    shot(scr, {'home': 'watch-tile-dots-home.png', 'todo': 'watch-todotile-lists.png',
               'level': 'watch-tile-dots-level.png', 'sets': 'watch-tile-dots-sets.png'}[name])
    if name == 'level':
        e.hook(0x2c288ef4, lambda em: setattr(s, 'tick', s.tick + 1) or s.tick)
    stock_leave(scr)
    if name == 'level': e.hook(0x2c288ef4, lambda em: s.tick)
    assert not s.live and not s.double_free, (name, s.live)
s.assert_clean('visual tile captures')
print('Current tile layouts captured and freed')
