#!/usr/bin/env python3
"""Exercise a 128 KiB app through both the firmware tile loader and Shortcuts.

Run: CAPTURE_SCRIPT=watch/capture_f3x_limit.py scripts/capture-watch --stock build/watch-emulator-private/stock-aza3.bin
Uses the same emulated firmware, file service and allocator as capture_shortcuts.py.
"""
import struct
from pathlib import Path

src = (Path(__file__).resolve().parent / "capture_shortcuts.py").read_text().split("# ---- 1. the tile builds Shortcuts")[0]
# The shared harness normally rebuilds every app. This test uses the previously
# built Shortcuts and Sets timer, so concurrent edits to unrelated apps do not matter.
src = src.replace('exec(compile(_src, "capture_tile.py", "exec"), globals())', '_src = _src.replace(\'run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)\', "pass")\nexec(compile(_src, "capture_tile.py", "exec"), globals())')
exec(compile(src, "capture_shortcuts.py", "exec"), globals())
import f3x
f3x.MAX_IMAGE = 0x20004

def large(raw, n):
    app = f3x.parse(raw)
    image = bytearray(app["image"])
    assert len(image) < 0x10000
    image.extend(bytes(n - len(image)))
    struct.pack_into("<I", image, 0x10000, f3x.LINK_BASE + 0x10)
    return f3x.pack(app["name"], bytes(image), app["app_off"], app["relocs"] + [0x10000], app["icon"])

def block_for(before, size):
    found = [p for p, n in s.live.items() if p not in before and size <= n <= size + 8192]
    assert len(found) == 1, found
    assert e.u32(found[0] + 0x10000) == found[0] + 0x10

# Tile loader: real app code executes, and a relocation above 64 KiB is applied.
s.virtual["/user/tiles.cfg"] = cfg(b"TIL1", [0, 0xff, 0xff, 0xff, 0xff])
s.virtual[HOME_PATH] = large(HOME, 0x20000)
before = dict(s.live); scr = stock_create()
block_for(before, 0x20000)
stock_leave(scr); assert s.live == before
s.virtual[HOME_PATH] = large(HOME, 0x20004)
scr = stock_create(); assert not any(n >= 0x20000 for n in s.live.values())
stock_leave(scr); assert s.live == before

# Shortcuts embeds its own loader: run the same boundary via a grid cell.
s.virtual[HOME_PATH] = HOME
s.virtual["/user/tiles.cfg"] = cfg(b"TIL1", [3, 0xff, 0xff, 0xff, 0xff])
sets_path = "/user/hub/a01.f3x"
sets = s.virtual[sets_path]
s.virtual[sets_path] = large(sets, 0x20000)
scr, _, _, cells, _ = build([1]); before = dict(s.live)
tap(scr, *center(cells[0])); block_for(before, 0x20000)
stock_leave(scr); assert not s.live
s.virtual[sets_path] = large(sets, 0x20004)
scr, _, _, cells, _ = build([1]); before = dict(s.live)
tap(scr, *center(cells[0])); assert s.live == before
stock_leave(scr); assert not s.live
print("F3X image limit: both loaders accept 128 KiB, relocate above 64 KiB and reject larger images")
