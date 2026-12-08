#!/usr/bin/env python3
"""tiles_cfg.py: build, check and (only on request) write /user/tiles.cfg, the file that tells the tile glue (watch/tile_host.c, docs/tiles-feasibility.md) which installed .f3x slot each patched stock tile hosts.

    python3 watch/tiles_cfg.py                                              # the defaults, as hex (world clock 0, together 6, the others none)
    python3 watch/tiles_cfg.py --stress 6 --steps 0 --food none            # one tile per option: a slot 0..15, or none
    python3 watch/tiles_cfg.py --stress 6 --out tiles.cfg                  # also save the 13 bytes locally
    python3 watch/tiles_cfg.py --check tiles.cfg                           # decode and verify a file
    python3 watch/tiles_cfg.py --stress 6 --addr AA:BB:CC:DD:EE:FF --write # write it to the band, read it back, compare (needs the Bluetooth patches of the package; never run by the tests against a real band)

Format (13 bytes): "TIL1" | world clock, together, stress, steps, food: slot 0..15, 0xff = none, or 0xfe = original for the last four | CRC-32 of the first 9 bytes, little endian.
Original is for preparing or checking a local file only: direct writes are refused because this tool cannot verify running firmware support.
Writing is the only thing that touches the watch and it can only write the single path /user/tiles.cfg with content that passes the same validation (the guard is modelled on f3x_install.py).
Standard library only; the toolkit (f3_link, f3_flash) is imported only for --write."""
import argparse, os, re, struct, sys, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
PATH = "/user/tiles.cfg"
MAGIC = b"TIL1"
TILES = ("world-clock", "together", "stress", "steps", "food")           # the fixed order of the file
NONE = 0xff
ORIGINAL = 0xfe


class Error(Exception): pass


def defaults():
    """the glue's defaults, read from watch/tile_config.h (the single source)"""
    text = (HERE / "tile_config.h").read_text(); out = []
    for name in ("WORLD", "TOGETHER", "STRESS", "STEPS", "FOOD"):
        m = re.search(r"^#define\s+TILE_DEF_%s\s+(0x[0-9a-fA-F]+|\d+)\b" % name, text, re.M)
        if not m: raise Error("TILE_DEF_%s missing in tile_config.h" % name)
        out.append(int(m.group(1), 0))
    return out


def parse_slot(text):
    if text.lower() in ("none", "-", "0xff", "255"): return NONE
    if text.lower() in ("original", "0xfe", "254"): return ORIGINAL
    try: n = int(text, 0)
    except ValueError: raise Error("%r is not a slot (0..15) or 'none'" % text)
    if not 0 <= n <= 15: raise Error("slot %d is out of range: 0..15 or none" % n)
    return n


def encode(slots):
    if len(slots) != len(TILES): raise Error("need %d slots" % len(TILES))
    for i, s in enumerate(slots):
        if not (0 <= s <= 15 or s == NONE or (i != 0 and s == ORIGINAL)): raise Error("invalid choice %r for %s" % (s, TILES[i]))
    body = MAGIC + bytes(slots)
    return body + struct.pack("<I", zlib.crc32(body))


def decode(data):
    """-> the five slots, or raises Error (what the glue rejects: wrong length, magic, CRC or range)"""
    if len(data) != 13: raise Error("a cfg file is exactly 13 bytes, this one has %d" % len(data))
    if data[:4] != MAGIC: raise Error("bad magic %r" % data[:4])
    if struct.unpack("<I", data[9:])[0] != zlib.crc32(data[:9]): raise Error("bad CRC")
    slots = list(data[4:9])
    for i, s in enumerate(slots):
        if not (0 <= s <= 15 or s == NONE or (i != 0 and s == ORIGINAL)): raise Error("invalid choice %#x for %s" % (s, TILES[i]))
    return slots


def describe(slots): return ", ".join("%s: %s" % (n, "none" if s == NONE else "original" if s == ORIGINAL else "slot %d (/user/hub/a%02d.f3x)" % (s, s)) for n, s in zip(TILES, slots))


def write(link, data, path, trace=None):
    """the only write of this tool: refuses every path but /user/tiles.cfg and every content the glue would not accept"""
    import f3_flash as F
    if path != PATH: raise Error("refusing to write %r: only %s can be written" % (path, PATH))
    if ORIGINAL in decode(data): raise Error("original tiles cannot be written by this tool: running firmware support cannot be verified")
    F.write_file(link, data, path, trace=trace)


def main(argv=None, connect=None, say=print):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    for t in TILES: ap.add_argument("--" + t, metavar="SLOT|none|original", help="slot 0..15, none, or original (except World Clock); original is local output only")
    ap.add_argument("--out", help="also save the bytes to this local file"); ap.add_argument("--check", metavar="FILE", help="decode and verify a local cfg file, then stop")
    ap.add_argument("--write", action="store_true", help="write /user/tiles.cfg to the band (needs --addr), then read it back and compare")
    ap.add_argument("--addr", help="the band's Bluetooth address"); ap.add_argument("--toolkit", default=os.environ.get("F3_TOOLKIT", "/opt/fit3-toolkit"))
    a = ap.parse_args(argv)
    try:
        if a.check:
            slots = decode(Path(a.check).read_bytes()); say("valid: " + describe(slots)); return 0
        slots = defaults()
        for i, t in enumerate(TILES):
            v = getattr(a, t.replace("-", "_"))
            if v is not None: slots[i] = parse_slot(v)
        data = encode(slots); say("tiles.cfg " + data.hex()); say(describe(slots))
        real = [s for s in slots if 0 <= s <= 15]
        if len(set(real)) != len(real): say("note: two tiles host the same slot; both work, but an app that saves files (To-do) would have two instances open at once")
        if a.out: Path(a.out).write_bytes(data); say("saved " + a.out)
        if not a.write: return 0
        if ORIGINAL in slots: raise Error("original tiles cannot be written by this tool: running firmware support cannot be verified")
        if not a.addr: raise Error("--write needs --addr")
        for part in ("src/device",): sys.path.insert(0, str(Path(a.toolkit) / part))
        import f3_link as L
        link = (connect or (lambda: L.open_link(a.addr)))()
        try: write(link, data, PATH)
        finally: link.close()
        link = (connect or (lambda: L.open_link(a.addr)))()
        try: got = L.read_raw(link, PATH, limit=64)
        finally: link.close()
        if got != data: raise Error("the file on the band differs from what was written: do not rely on it, write again")
        say("written and read back identical: %s (%d bytes); it is read each time a tile is built, no restart needed" % (PATH, len(data))); return 0
    except Error as e:
        say("ERROR: %s" % e); return 1
    except Exception as e:                                           # the toolkit's link errors
        say("ERROR: %s" % e); return 1


if __name__ == "__main__": sys.exit(main())
