#!/usr/bin/env python3
"""shortcuts_cfg.py: build, check and (only on request) write /user/shortcuts.cfg, the file that tells the Shortcuts band app (watch/shortcuts_app.c, docs/shortcuts-app.md) which installed .f3x slot each of its eight grid cells holds.

    python3 watch/shortcuts_cfg.py                                          # all eight cells empty, as hex
    python3 watch/shortcuts_cfg.py --cells 0,6,none,3                       # cells left to right, top to bottom: a slot 0..15 or none; fewer than eight = the rest empty
    python3 watch/shortcuts_cfg.py --cells 0,6 --out shortcuts.cfg          # also save the 16 bytes locally
    python3 watch/shortcuts_cfg.py --check shortcuts.cfg                    # decode and verify a file
    python3 watch/shortcuts_cfg.py --cells 0,6 --addr AA:BB:CC:DD:EE:FF --write   # write it to the band, read it back, compare (never run by the tests against a real band)

Format (16 bytes, watch/shortcuts_config.h): "SCT1" | eight cell bytes: slot 0..15 or 0xff = empty | CRC-32 (zlib.crc32) of the first 12 bytes, little endian.
Writing is the only thing that touches the watch and it can only write the single path /user/shortcuts.cfg with content that passes the same validation (the guard is modelled on tiles_cfg.py).
Standard library only; the toolkit (f3_link, f3_flash) is imported only for --write."""
import argparse, os, re, struct, sys, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
PATH = "/user/shortcuts.cfg"
MAGIC = b"SCT1"
N = 8
NONE = 0xff


class Error(Exception): pass


def header_constants():
    """(path, cells) as watch/shortcuts_config.h defines them; the module's own constants must agree (one source, checked)"""
    text = (HERE / "shortcuts_config.h").read_text()
    path = re.search(r'^#define\s+SC_CFG_PATH\s+"([^"]+)"', text, re.M); n = re.search(r"^#define\s+SC_N\s+(\d+)\b", text, re.M)
    magic = re.search(r"^#define\s+SC_CFG_MAGIC\s+(0x[0-9a-fA-F]+)u?\b", text, re.M)
    if not (path and n and magic): raise Error("SC_CFG_PATH, SC_N or SC_CFG_MAGIC missing in shortcuts_config.h")
    if path.group(1) != PATH or int(n.group(1)) != N or int(magic.group(1), 16).to_bytes(4, "little") != MAGIC: raise Error("shortcuts_config.h and shortcuts_cfg.py disagree")
    return path.group(1), int(n.group(1))


def parse_slot(text):
    text = text.strip()
    if text.lower() in ("none", "-", "", "0xff", "255"): return NONE
    try: n = int(text, 0)
    except ValueError: raise Error("%r is not a slot (0..15) or 'none'" % text)
    if not 0 <= n <= 15: raise Error("slot %d is out of range: 0..15 or none" % n)
    return n


def parse_cells(text):
    parts = text.split(",") if text else []
    if len(parts) > N: raise Error("at most %d cells" % N)
    return [parse_slot(p) for p in parts] + [NONE] * (N - len(parts))


def encode(slots):
    if len(slots) != N: raise Error("need %d cells" % N)
    for s in slots:
        if not (0 <= s <= 15 or s == NONE): raise Error("slot %r is out of range: 0..15 or none" % s)
    body = MAGIC + bytes(slots)
    return body + struct.pack("<I", zlib.crc32(body))


def decode(data):
    """-> the eight cells, or raises Error (what the app rejects, and then shows all cells empty: wrong length, magic, CRC or range)"""
    if len(data) != 16: raise Error("a cfg file is exactly 16 bytes, this one has %d" % len(data))
    if data[:4] != MAGIC: raise Error("bad magic %r" % data[:4])
    if struct.unpack("<I", data[12:])[0] != zlib.crc32(data[:12]): raise Error("bad CRC")
    slots = list(data[4:12])
    for s in slots:
        if not (0 <= s <= 15 or s == NONE): raise Error("cell byte %#x out of range" % s)
    return slots


def describe(slots): return ", ".join("%d: %s" % (i + 1, "empty" if s == NONE else "slot %d (/user/hub/a%02d.f3x)" % (s, s)) for i, s in enumerate(slots))


def write(link, data, path, trace=None):
    """the only write of this tool: refuses every path but /user/shortcuts.cfg and every content the app would not accept"""
    import f3_flash as F
    if path != PATH: raise Error("refusing to write %r: only %s can be written" % (path, PATH))
    decode(data)
    F.write_file(link, data, path, trace=trace)


def main(argv=None, connect=None, say=print):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cells", metavar="SLOT,SLOT,...", default="", help="the cells, left to right then top to bottom: slot 0..15 or none (default: all empty)")
    ap.add_argument("--out", help="also save the bytes to this local file"); ap.add_argument("--check", metavar="FILE", help="decode and verify a local cfg file, then stop")
    ap.add_argument("--write", action="store_true", help="write /user/shortcuts.cfg to the band (needs --addr), then read it back and compare")
    ap.add_argument("--addr", help="the band's Bluetooth address"); ap.add_argument("--toolkit", default=os.environ.get("F3_TOOLKIT", "/opt/fit3-toolkit"))
    a = ap.parse_args(argv)
    try:
        header_constants()
        if a.check:
            slots = decode(Path(a.check).read_bytes()); say("valid: " + describe(slots)); return 0
        slots = parse_cells(a.cells)
        data = encode(slots); say("shortcuts.cfg " + data.hex()); say(describe(slots))
        real = [s for s in slots if s != NONE]
        if len(set(real)) != len(real): say("note: a slot appears in two cells; both work, but the on-band picker only offers apps not yet in the grid")
        if a.out: Path(a.out).write_bytes(data); say("saved " + a.out)
        if not a.write: return 0
        if not a.addr: raise Error("--write needs --addr")
        sys.path.insert(0, str(Path(a.toolkit) / "src/device"))
        import f3_link as L
        link = (connect or (lambda: L.open_link(a.addr)))()
        try: write(link, data, PATH)
        finally: link.close()
        link = (connect or (lambda: L.open_link(a.addr)))()
        try: got = L.read_raw(link, PATH, limit=64)
        finally: link.close()
        if got != data: raise Error("the file on the band differs from what was written: do not rely on it, write again")
        say("written and read back identical: %s (%d bytes); the app reads it each time it is opened" % (PATH, len(data))); return 0
    except Error as e:
        say("ERROR: %s" % e); return 1
    except Exception as e:                                           # the toolkit's link errors
        say("ERROR: %s" % e); return 1


if __name__ == "__main__": sys.exit(main())
