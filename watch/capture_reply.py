#!/usr/bin/env python3
"""Emulator test of the "Write reply" row (watch/reply_host.c) in the tile package: the two patched page builders, the row on the stock Reply page, the /user/kbd.cfg rules
(kbd_config.h), the keyboard window hosting the installed Reply stub (watch/reply_stub.c) through the ReplyCtx (reply_app.h), the send with the notice's seq_id, and back without sending.

    CAPTURE_SCRIPT=watch/capture_reply.py ./scripts/capture-watch            (builds the tile package and the stub; --package to test a prebuilt one)

Runs the main image in the toolkit's rig (src/emu/rig.py, as its test_kbd.py): the window manager calls, the heap, the files, the reply sender (0x2c112f58), the link check (0x2c0e6ef4) and
the notice lookup (0x2c0ed1f8) are Python stand-ins. Not modelled: the real window manager and its slide, the phone, the RTOS. Never flashes a band."""
import struct, subprocess, sys, zlib
from emu_harness import ROOT, make_parser, prepare
parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--package", type=__import__("pathlib").Path, help="test this prebuilt tile package instead of building one")
args = parser.parse_args()
env = prepare(args, kind="tile", tile_flags=("--reply-keyboard-hook",), announce=False)
from rig import Rig, A, BACK, bl_target

STUB = ROOT / "build/reply/reply_stub.f3x"
subprocess.run(["python3", str(ROOT / "watch/build.py"), "--only", "reply_stub", "--reply-stub-out", str(STUB)], check=True, stdout=subprocess.DEVNULL)
SITE_MAIN, SITE_REFRESH, STOCK_MAIN, STOCK_REFRESH, RH_ID = 0x2c1d0f92, 0x2c1d2598, 0x2c1d09d0, 0x2c1d0b94, 0x9c
REC = 0x200fb4e4 + RH_ID * 0x30
SCREEN_PTR = 0x201160a0
CTX_MAGIC, CFG_PATH, SLOT, SLOT_PATH = 0x3152424b, "/user/kbd.cfg", 5, "/user/hub/a05.f3x"
H_SEQ, H_TIMER = 12, 40                                                       # ReplyHost: ReplyCtx (12 bytes), seq, adopted, app, st, blk, scr, over, timer

raw = env.main.read_bytes()
import fwx
stock_raw = fwx.components(env.stock)[fwx.MAIN]
r = Rig(str(env.main)); e = r.e; r.heap_next = 0x207c0000; e.max_insns = 300_000_000
r.sent = []; r.linked = 1; r.seq = 0x1234abcd; r.replies = ["Yes", "No thanks", "On my way"]; r.fetches = []
e.hook(0x2c112f58, lambda em: r.sent.append((em.arg(0), em.read(em.arg(1), em.arg(2)), em.arg(2))) or 1)
e.hook(0x2c0e6ef4, lambda em: r.linked)
e.hook(0x2c0ed1f8, lambda em: (em.w32(em.arg(0) + 0x124, r.seq), r.fetches.append((em.arg(2), em.arg(3)))) and 0)
def _reply_text(em):
    b = r.replies[em.arg(2)].encode(); em.write(em.arg(0) + 1, b + b"\0"); return 1
e.hook(0x2c0ec1bc, lambda em: len(r.replies)); e.hook(0x2c0ec194, _reply_text)
font = e.u32(0x2010b0e0 + 4 * 8)
e.hook(0x2c213a90, lambda em: font); e.hook(0x2c2138cc, lambda em: e.put_cstr("No quick replies")); e.hook(0x2c27b610, lambda em: 0); e.hook(0x2c1cfc08, lambda em: 0)
r.current = 0x1a; e.hook(0x2c224d90, lambda em: r.current)
r.timers_deleted = []; e.hook(0x2c28a448, lambda em: r.timers_deleted.append(em.arg(0)) or 0)

res = []
def ok(name, cond, obs=""):
    res.append(bool(cond)); print("%s %s %s" % ("PASS" if cond else "FAIL", name, obs if not cond else ""))

# ---- 1. the patched sites
hm, hr = bl_target(raw, SITE_MAIN), bl_target(raw, SITE_REFRESH)
ok("both page builders now go into the loader (tail call of the reply icon's page, the refresh call)", all(0x2c3a0524 <= x < 0x2c3b0000 for x in (hm, hr)) and hm != hr, (hex(hm), hex(hr)))
ok("the stock image had the stock builders at those sites", (bl_target(stock_raw, SITE_MAIN), bl_target(stock_raw, SITE_REFRESH)) == (STOCK_MAIN, STOCK_REFRESH))

# ---- 2. the row on the page
box = lambda o: [e.i32(o + 0x14 + 4 * k) for k in range(4)]
def page(kind, n):
    r.replies = ["Yes", "No thanks", "On my way"][:n]; scr = e.call(A["obj_create"], 0); e.w32(SCREEN_PTR, scr)
    if kind == "main": e.call(hm, scr, 4, 0x55)
    else: e.call(hr)
    e.call(A["update_layout"], scr); return scr
for kind in ("main", "refresh"):
    scr = page(kind, 3); kids = r.children(r.children(scr)[0]); texts = [r.alltext(k) for k in kids]
    ok("[%s] the Reply page has the stock rows and one 'Write reply' row" % kind, texts.count(["Write reply"]) == 1 and all([t] in texts for t in ("Yes", "No thanks", "On my way")), texts)
    if ["Write reply"] in texts:
        yo = box(kids[texts.index(["Write reply"])]); ys = [box(kids[texts.index([t])]) for t in ("Yes", "No thanks", "On my way")]
        ok("[%s] the row is above the first stock row, as wide and high, the stock order kept" % kind, yo[3] < ys[0][1] < ys[1][1] < ys[2][1] and yo[2] - yo[0] == ys[0][2] - ys[0][0] and yo[3] - yo[1] == ys[0][3] - ys[0][1], (yo, ys))
    e.call(A["obj_del"], scr)
    scr = page(kind, 0); texts = [r.alltext(k) for k in r.children(r.children(scr)[0])]
    ok("[%s] with no stored replies the row is there once" % kind, texts.count(["Write reply"]) == 1, texts); e.call(A["obj_del"], scr)

scr = page("main", 3)
def row():
    kids = r.children(r.children(scr)[0]); return [k for k in kids if r.alltext(k) == ["Write reply"]][0]
word = lambda k: e.u32(REC + 4 * k)
def tap():
    """a tap on the row: the block handed to wm_open, or None"""
    r.calls.clear(); r.click(row()); wo = [c for c in r.calls if c[0] == "wm_open"]
    return wo[0][3] if len(wo) == 1 and wo[0][1:3] == (2, RH_ID) and wo[0][4] == 0xf else None
r.seq = 0
ok("a tap while the notice lookup finds nothing (seq 0) opens no window", tap() is None and not [c for c in r.calls if c[0] == "wm_open"], r.calls)
r.seq = 0x1234abcd; r.fetches.clear()
blk = tap()
ok("a tap on the row opens window 0x9c with a block (wm_open 2, 0x9c, block, 0xf)", blk is not None, r.calls)
ok("the block carries the ReplyCtx (magic, ABI 1, max 100, submit in the loader) and the notice's seq_id", e.u32(blk) == CTX_MAGIC and e.u32(blk + 4) == 1 | 100 << 16 and 0x2c3a0524 <= e.u32(blk + 8) & ~1 < 0x2c3b0000 and e.u32(blk + H_SEQ) == r.seq, [hex(e.u32(blk + 4 * i)) for i in range(4)])
ok("the lookup used the ids the stock builder stored (0x55, 4)", r.fetches == [(0x55, 4)], r.fetches)
ok("the window record of 0x9c: id and flags 0x01d3009c, create, event and the nop hooks in the loader", word(0) == 0x01d3009c and all(0x2c3a0524 <= word(k) & ~1 < 0x2c3b0000 for k in (7, 9, 10, 11)), [hex(word(k)) for k in (0, 7, 9)])
CREATE, EV = word(7) & ~1, word(9) & ~1
ok("the window answers (0, 0) with set_current 0x9c, (0, 8) with 0x2c4, others with 0", e.call(EV, 0, 0, 0) == 0 and ("set_current", RH_ID) in r.calls and e.call(EV, 0, 8, 0) == 0x2c4 and e.call(EV, 0, 6, 0) == 0)
r.current = RH_ID; r.calls.clear(); r.click(row()); ok("a tap while window 0x9c is current opens nothing", not [c for c in r.calls if c[0] == "wm_open"], r.calls); r.current = 0x1a

def open_win(b):
    win = e.call(CREATE, b); e.w32(REC + 0x10, win); return win
def close(win):
    r.freed.clear(); e.call(A["obj_del"], win); return list(r.freed)
def has(win, s): return any(s in t for t in r.alltext(win))

# ---- 3. the cfg rules
stub = STUB.read_bytes(); hcrc = struct.unpack_from("<I", stub, 24)[0]
def cfg(slot, h, pad=b"\0\0\0"):
    b = b"KBD1" + bytes([slot]) + pad + struct.pack("<I", h); return b + struct.pack("<I", zlib.crc32(b))
H_APP = 20
win = open_win(blk); ok("no /user/kbd.cfg: 'No keyboard selected', nothing loaded", has(win, "No keyboard") and e.u32(blk + H_APP) == 0, r.alltext(win))
r.scr = win; r.calls.clear(); r.gesture(2); r.gesture(2)
ok("... a swipe there leaves once without sending, a second swipe opens nothing", [c for c in r.calls if c[0] == "wm_open"] == [("wm_open", 3, 0xffffffff, 0, BACK)] and not r.sent, r.calls)
fr = close(win); ok("... and deleting the window frees the block", blk in fr, [hex(x) for x in fr])
for name, data in (("bad CRC", cfg(SLOT, hcrc)[:-1] + b"\0"), ("short", cfg(SLOT, hcrc)[:15]), ("long", cfg(SLOT, hcrc) + b"\0"), ("slot 16", cfg(16, hcrc)), ("nonzero pad", cfg(SLOT, hcrc, b"\0\1\0"))):
    r.files[CFG_PATH] = data; b = tap(); win = open_win(b)
    ok("kbd.cfg %s: 'No keyboard selected'" % name, has(win, "No keyboard") and not has(win, "Send ok"), r.alltext(win)); close(win)
r.files[CFG_PATH] = cfg(SLOT, hcrc); b = tap(); win = open_win(b)
ok("a valid selection of an empty slot: 'Keyboard changed'", has(win, "Keyboard changed") and not has(win, "Send ok"), r.alltext(win)); close(win)
r.files[SLOT_PATH] = stub; r.files[CFG_PATH] = cfg(SLOT, hcrc ^ 1); b = tap(); win = open_win(b)
ok("a selection whose header CRC no longer matches the slot: 'Keyboard changed', nothing loaded", has(win, "Keyboard changed") and not has(win, "Send ok"), r.alltext(win)); close(win)

# ---- 4. the stub sends through the glue
r.files[CFG_PATH] = cfg(SLOT, hcrc); b = tap(); r.freed.clear(); win = open_win(b)
ok("a valid selection loads the stub: its screen shows 'Send ok' and its user_data is the block", has(win, "Send ok") and has(win, "Reply stub") and e.u32(win + 0x10) == b, r.alltext(win))
again = e.call(CREATE, b); ok("the same block cannot be adopted twice (a second create shows the plain message)", has(again, "Open this from") and not has(again, "Send ok"), r.alltext(again)); e.call(A["obj_del"], again)
pill = lambda w: [c for c in r.children(w) if r.alltext(c) == ["Send ok"]][0]
r.linked = 0; n = len(r.sent); r.calls.clear(); r.click(pill(win))
ok("no phone link: nothing sent, 'Phone not connected', the stub got REPLY_E_LINK", len(r.sent) == n and has(win, "Phone not") and has(win, "no phone link") and ("motor", 4, 1) in r.calls, r.alltext(win))
t = e.u32(b + H_TIMER); r.tick += 1600; r.calls.clear(); e.call(e.u32(t + 8), t)
ok("the message goes away after 1.5 s and the window stays", not has(win, "Phone not") and not [c for c in r.calls if c[0] == "wm_open"], r.alltext(win))
r.linked = 1; r.calls.clear(); r.click(pill(win))
ok("Send ok reaches the reply sender with the notice's seq_id and the text: (seq, 'ok', 2)", r.sent[n:] == [(r.seq, b"ok", 2)], r.sent[n:])
ok("... 'Sent' with a buzz, the stub got REPLY_OK", has(win, "Sent") and has(win, "submitted") and ("motor", 1, 1) in r.calls, r.alltext(win))
n = len(r.sent); r.click(pill(win)); ok("a second submit after the send is refused (nothing sent)", len(r.sent) == n)
r.calls.clear(); r.tick += 300; e.call(e.u32(t + 8), t); ok("the window does not leave before 700 ms", not [c for c in r.calls if c[0] == "wm_open"])
r.tick += 500; e.call(e.u32(t + 8), t); ok("then it leaves once (wm_open 3, -1, 0, back)", [c for c in r.calls if c[0] == "wm_open"] == [("wm_open", 3, 0xffffffff, 0, BACK)], r.calls)
r.calls.clear(); r.tick += 500; e.call(e.u32(t + 8), t); ok("... and only once", not [c for c in r.calls if c[0] == "wm_open"], r.calls)
fr = close(win); ok("deleting the window frees the stub's state, its code block and the host block, and deletes the timer", len(fr) >= 3 and b in fr and t in r.timers_deleted, [hex(x) for x in fr])

# ---- 5. back leaves without sending
b = tap(); win = open_win(b); r.scr = win; n = len(r.sent); r.calls.clear(); r.gesture(2)
ok("a right swipe in the keyboard leaves without sending (stub's back returns 0) and is consumed", ("wm_open", 3, 0xffffffff, 0, BACK) in r.calls and ("consume",) in r.calls and len(r.sent) == n, r.calls)
r.calls.clear(); r.gesture(2); ok("a second swipe while leaving does not open again", not [c for c in r.calls if c[0] == "wm_open"] and ("consume",) in r.calls, r.calls)
fr = close(win); ok("... and the teardown frees the host block", b in fr)

# ---- 6. bad arguments
for arg in (0, 5, 0x20000002, 0x40000000):
    win = e.call(CREATE, arg); ok("argument %#x: 'Open this from a notification', nothing loaded" % arg, has(win, "Open this from") and not has(win, "Send ok"), r.alltext(win)); e.call(A["obj_del"], win)
e.call(A["obj_del"], scr)
print("%d/%d passed" % (sum(res), len(res)))
sys.exit(0 if all(res) else 1)
